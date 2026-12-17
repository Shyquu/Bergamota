// The Vulkan renderer: the PICA's draws, its buffers as images. One device,
// one queue and one command buffer, recorded as the command lists come and
// submitted when something needs what it drew (docs/vulkan-renderer.md).

#include "impl.h"

#include <atomic>
#include <cctype>
#include <thread>

namespace runtime {

VulkanRenderer::VulkanRenderer(Memory &memory, const std::vector<std::string> &instance_extensions)
    : impl_(std::make_unique<Impl>(*this, memory, instance_extensions)) {
    if (!impl_->init()) return;
    // the CPU's accesses to what was drawn bring it down first (memory's guards)
    memory.gpu_sync = [this, &memory](uint32_t vaddr, uint32_t size, bool write) {
        uint32_t paddr = vaddr >= map::VRAM_VADDR && vaddr < map::VRAM_VADDR + map::VRAM_SIZE
                             ? map::VRAM_PADDR + (vaddr - map::VRAM_VADDR)
                             : map::FCRAM_PADDR + (vaddr - memory.linear_base);
        impl_->cause = 0;
        impl_->sync(paddr, size, write);
    };
}

VulkanRenderer::~VulkanRenderer() {
    impl_->memory.gpu_sync = nullptr;
    impl_->stop_preloading = true;
    for (auto &t : impl_->preloaders) t.join();
    impl_->shutdown();
}

bool VulkanRenderer::ready() const { return impl_->device != VK_NULL_HANDLE; }

void VulkanRenderer::translation_counts(uint64_t &compiled, uint64_t &loaded, uint64_t &failed) const {
    compiled = loaded = failed = 0;
    if (!impl_->translator) return;
    compiled = impl_->translator->compiled, loaded = impl_->translator->loaded, failed = impl_->translator->failed;
}

void VulkanRenderer::textures_from(const std::vector<std::filesystem::path> &folders, LoadImage load, bool preload) {
    if (!ready()) return;
    Impl &d = *impl_;
    d.load_image = std::move(load);
    // each folder a pack of its own (its pack.json, or a legacy pack's
    // rules), the first to give a hash a file keeping it
    for (const std::filesystem::path &folder : folders) {
        if (size_t taken = d.packs.add_folder(folder))
            std::fprintf(stderr, "runtime: %zu textures of our own in %s\n", taken, folder.string().c_str());
    }
    if (preload && !d.packs.empty()) d.preload_replacements();
}

void VulkanRenderer::dump_textures(const std::filesystem::path &folder, SaveImage save) {
    if (!ready()) return;
    std::error_code e;
    std::filesystem::create_directories(folder, e);
    // a pack as it is: Azahar's pack.json beside the dumps (the new hash)
    write_pack_template(folder);
    impl_->dump_folder = folder;
    impl_->save_image = std::move(save);
}

namespace {
using clock = std::chrono::steady_clock;
double since(clock::time_point t) { return std::chrono::duration<double>(clock::now() - t).count(); }
} // namespace

void VulkanRenderer::cache_in(const std::string &folder) {
    if (!ready()) return;
    Impl &d = *impl_;
    d.cache_folder = std::filesystem::u8path(folder);
    if (d.translator) d.translator->cache_in(d.cache_folder);
    // the driver's pipelines from the last run, merged into the cache
    if (FILE *f = open_file(d.cache_folder / "pipelines.bin", "rb")) {
        std::vector<uint8_t> data;
        uint8_t chunk[65536];
        for (size_t n; (n = std::fread(chunk, 1, sizeof chunk, f)) > 0;) data.insert(data.end(), chunk, chunk + n);
        std::fclose(f);
        VkPipelineCacheCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
        ci.initialDataSize = data.size();
        ci.pInitialData = data.data();
        VkPipelineCache old = VK_NULL_HANDLE;
        if (vkCreatePipelineCache(d.device, &ci, nullptr, &old) == VK_SUCCESS) {
            vkMergePipelineCaches(d.device, d.pipeline_cache, 1, &old);
            vkDestroyPipelineCache(d.device, old, nullptr);
        }
    }
    // the renderer's own pipelines a draw's state asked for in runs before
    // (generic-pipelines.txt), made now, side by side, before the game runs:
    // made on the GPU's thread when first asked for, each is a compile of the
    // whole fragment shader (Apple's GPUs blend in it), seconds of it in a
    // row with Metal's cache cold. RUNTIME_PIPELINE_WARM=0: not made ahead
    const char *warm = std::getenv("RUNTIME_PIPELINE_WARM");
    if (warm && warm[0] == '0') return;
    std::vector<uint64_t> keys;
    if (FILE *f = open_file(d.cache_folder / "generic-pipelines.txt", "r")) {
        unsigned long long key = 0;
        while (std::fscanf(f, "%llx", &key) == 1)
            if (!d.pipelines.count(key)) keys.push_back(key);
        std::fclose(f);
    }
    if (keys.empty()) return;
    const auto start = clock::now();
    std::vector<VkPipeline> made(keys.size(), VK_NULL_HANDLE);
    std::atomic<size_t> next{0};
    std::vector<std::thread> threads(std::min<size_t>(keys.size(), std::max(2u, std::thread::hardware_concurrency() / 2)));
    for (std::thread &t : threads)
        t = std::thread([&] {
            for (size_t i; (i = next++) < keys.size();)
                made[i] = d.make_pipeline(keys[i], (keys[i] >> 40) & 1, (keys[i] >> 41) & 1 ? d.vert_gpu : d.vert);
        });
    for (std::thread &t : threads) t.join();
    for (size_t i = 0; i < keys.size(); i++)
        if (made[i]) d.pipelines[keys[i]] = made[i];
    std::printf("vulkan: %zu pipelines from earlier runs made ahead in %.2f s\n", keys.size(), since(start));
}

void VulkanRenderer::draw(Pica &p, bool indexed) {
    if (!ready()) return;
    Impl &d = *impl_;
    auto t = clock::now();
    const auto &r = p.regs;
    const uint32_t fog = r[0x0E0] & 7, operation = r[COLOR_OPERATION] & 3;
    stats.lacking[0] += fog == 7 || operation == 1;
    stats.lacking[1] += (r[GEOSTAGE_CONFIG] & 3) == 2 && (r[GS_CONFIG] & 0xFF) > 2;
    // the inputs gathered here and the shader run on the GPU, or all of it here
    if (d.gpu_vertices && d.stage.gather(p, indexed, d.gathered)) {
        GpuDraw &live = d.live;
        std::swap(live.inputs, d.gathered.inputs);
        std::swap(live.indices, d.gathered.indices);
        live.stride = d.gathered.stride;
        d.gpu_unit(p, live);
        stats.time_vertices += since(t);
        t = clock::now();
        d.gpu_draw = &live;
        d.not_made = false;
        d.render(p);
        d.gpu_draw = nullptr;
        stats.time_render += since(t);
        if (!d.not_made) return;
        t = clock::now();
    }
    d.stage.draw(p, indexed, d.triangles);
    stats.time_vertices += since(t);
    t = clock::now();
    d.render(p);
    stats.time_render += since(t);
}

void VulkanRenderer::draw_immediate(Pica &p, const std::vector<std::array<Vec4, 16>> &vertices) {
    if (!ready()) return;
    impl_->stage.draw_immediate(p, vertices, impl_->triangles);
    impl_->render(p);
}

void VulkanRenderer::fill(uint32_t start, uint32_t end, uint32_t value, uint32_t width) {
    auto t = clock::now();
    if (ready()) impl_->cause = 2, impl_->fill(start, end, value, width);
    stats.time_sync += since(t);
}

bool VulkanRenderer::vblank(Pica &p) { return ready() && impl_->vblank(p); }

bool VulkanRenderer::display_transfer(const Transfer &transfer) {
    auto t = clock::now();
    bool done = ready() && impl_->transfer(transfer);
    stats.time_sync += since(t);
    return done;
}

void VulkanRenderer::sync(uint32_t paddr, uint32_t size, bool write) {
    auto t = clock::now();
    if (ready()) impl_->cause = 1, impl_->sync(paddr, size, write);
    stats.time_sync += since(t);
}

void VulkanRenderer::wait_for_shaders(bool on) {
    if (!std::getenv("RUNTIME_WAIT_FRAG")) impl_->wait_frag = on;
}

} // namespace runtime
