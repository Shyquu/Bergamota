// Save states without a game (state.h): the archive's round trips and its
// refusals, memory saved and loaded with its mappings, and a kernel saved in
// the middle of a wait that, loaded into another, goes on as the first does.

#include "runtime/kernel.h"
#include "runtime/memory.h"
#include "runtime/state.h"

#include <cstdio>
#include <map>

using namespace runtime;

namespace {

int failures = 0;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::printf("%s:%d: %s\n", __FILE__, __LINE__, #cond);                                                     \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

struct Sample {
    std::string name;
    std::u16string user;
    std::vector<uint32_t> words;
    std::vector<std::string> names;
    std::vector<bool> bits;
    std::map<uint32_t, std::string> by_id;
    std::optional<std::pair<uint32_t, uint32_t>> waiting[2];
    std::variant<uint32_t, std::string> either;
    std::deque<uint8_t> queue;
    std::set<uint32_t> ids;
    std::filesystem::path path;
    template <class A> void state(A &a) { a(name)(user)(words)(names)(bits)(by_id)(waiting)(either)(queue)(ids)(path); }
    bool operator==(const Sample &o) const {
        return name == o.name && user == o.user && words == o.words && names == o.names && bits == o.bits &&
               by_id == o.by_id && waiting[0] == o.waiting[0] && waiting[1] == o.waiting[1] && either == o.either &&
               queue == o.queue && ids == o.ids && path == o.path;
    }
};

void archive_round_trip() {
    Sample s{"a", u"b", {1, 2, 3}, {"x", ""}, {true, false, true}, {{7, "seven"}}, {std::pair{1u, 2u}, std::nullopt},
             std::string("text"), {9, 8}, {4, 5}, "states/one.state"};
    Archive out(false);
    out.mark("sample");
    out(s);
    Archive in(true);
    in.bytes = out.bytes;
    Sample back;
    in.mark("sample");
    in(back);
    CHECK(in.ok());
    CHECK(in.at == in.bytes.size());
    CHECK(back == s);

    // a file cut short, and one read as another section
    Archive cut(true);
    cut.bytes.assign(out.bytes.begin(), out.bytes.begin() + out.bytes.size() / 2);
    Sample half;
    cut.mark("sample");
    cut(half);
    CHECK(!cut.ok());
    Archive other(true);
    other.bytes = out.bytes;
    other.mark("kernel");
    CHECK(!other.ok());
}

void pages_left_out() {
    std::vector<uint8_t> memory(16 * 0x1000, 0);
    memory[3 * 0x1000 + 5] = 0xAB;
    memory[15 * 0x1000 + 0xFFF] = 0xCD;
    Archive out(false);
    out.pages(memory.data(), memory.size());
    // two pages and a byte for each of the sixteen
    CHECK(out.bytes.size() == 2 * 0x1000 + 16);
    std::vector<uint8_t> back(memory.size(), 0xEE);
    Archive in(true);
    in.bytes = out.bytes;
    in.pages(back.data(), back.size());
    CHECK(in.ok());
    CHECK(back == memory);
}

void memory_round_trip() {
    runtime::Memory a(false, 64u << 20);
    auto block = a.allocate(Region::Application, 0x3000);
    CHECK(block.has_value());
    a.map(0x08000000, block->paddr, 0x3000, RW, MemoryState::Private);
    a.write32(0x08000010, 0x12345678);
    a.write32(0x08002FFC, 0x9ABCDEF0);
    a.heap_top = 0x08003000;
    Archive out(false);
    a.state(out);

    runtime::Memory b(false, 64u << 20);
    Archive in(true);
    in.bytes = out.bytes;
    b.state(in);
    CHECK(in.ok());
    CHECK(b.read32(0x08000010) == 0x12345678);
    CHECK(b.read32(0x08002FFC) == 0x9ABCDEF0);
    CHECK(b.heap_top == 0x08003000);
    CHECK(b.mapping_at(0x08001000) && b.mapping_at(0x08001000)->paddr == block->paddr);
    CHECK(b.cpu_read_pages()[0x08000000 >> 12] != nullptr);
    CHECK(b.cpu_read_pages()[0x08003000 >> 12] == nullptr);
    // the allocator kept the block: the next one comes after it, in both
    CHECK(b.allocate(Region::Application, 0x1000)->paddr == a.allocate(Region::Application, 0x1000)->paddr);
}

struct Words : GuestMemory {
    std::map<uint32_t, uint32_t> words;
    uint32_t read32(uint32_t a) override { return words[a]; }
    void write32(uint32_t a, uint32_t v) override { words[a] = v; }
};

struct ManualClock : Clock {
    uint64_t now = 0;
    uint64_t ticks() override { return now; }
};

struct NoHooks : Hooks {
    uint32_t next_tls = 0x1FF82000;
    int prepared = 0;
    void request(Kernel &, Thread &, const std::string &, uint32_t) override {}
    void memory_syscall(Kernel &, Thread &, uint32_t) override {}
    uint32_t allocate_tls() override { return next_tls += 0x200; }
    void prepare(Context &) override { prepared++; }
};

struct World {
    Words memory;
    ManualClock clock;
    NoHooks hooks;
    Kernel kernel{memory, clock, hooks};
    Context &call(uint32_t number, std::initializer_list<uint32_t> regs) {
        Context &c = kernel.current()->context;
        uint32_t i = 0;
        for (uint32_t r : regs) c.r[i++] = r;
        kernel.syscall(number);
        return c;
    }
};

// a parks on an arbiter, b on an event with a timeout; then the same moves
// in the first kernel and in one loaded from it
void kernel_round_trip() {
    World w;
    ThreadId a = w.kernel.start(0x100000, 0x10000000, 0x30);
    w.kernel.schedule();
    w.call(0x08, {0x31, 0x100100, 7, 0x0FF00000, 0}); // thread b
    uint32_t arbiter = w.call(0x21, {}).r[1];
    uint32_t event = w.call(0x17, {0, 0}).r[1]; // one-shot
    w.memory.words[0x2000] = 0;
    w.call(0x22, {arbiter, 0x2000, 1, 1, 0, 0});
    w.kernel.schedule();
    ThreadId b = w.kernel.current()->id;
    CHECK(b != a);
    w.kernel.current()->context.r[5] = 0x55;
    w.kernel.current()->vfp[3] = 0x3F800000;
    w.call(0x24, {event, 0, 1000000, 0}); // a millisecond at most
    CHECK(!w.kernel.schedule());

    Archive out(false);
    w.kernel.state(out);
    World v;
    Archive in(true);
    in.bytes = out.bytes;
    v.kernel.state(in);
    CHECK(in.ok());
    CHECK(v.hooks.prepared == 2);
    CHECK(v.kernel.thread(b).context.r[5] == 0x55);
    CHECK(v.kernel.thread(b).context.vfp == v.kernel.thread(b).vfp);
    CHECK(v.kernel.thread(b).context.vfp[3] == 0x3F800000);
    CHECK(v.kernel.thread(a).status == ThreadStatus::WaitArbiter);

    // time passes: b's wait times out in both, then b signals the arbiter
    for (World *x : {&w, &v}) {
        x->memory.words = w.memory.words;
        x->clock.now = 1000000;
        CHECK(x->kernel.schedule());
        CHECK(x->kernel.current()->id == b);
        CHECK(x->kernel.current()->context.r[0] == result::TIMEOUT);
        x->call(0x22, {arbiter, 0x2000, 0, 1, 0, 0});
        CHECK(x->kernel.schedule());
        CHECK(x->kernel.current()->id == a);
        CHECK(x->kernel.current()->context.r[0] == 0);
        // a new handle comes next in order in both
        CHECK(x->call(0x17, {0, 0}).r[1] == event + 1);
    }
}

} // namespace

int main() {
    archive_round_trip();
    pages_left_out();
    memory_round_trip();
    kernel_round_trip();
    if (failures) {
        std::printf("%d failures\n", failures);
        return 1;
    }
    std::printf("state: all passed\n");
    return 0;
}
