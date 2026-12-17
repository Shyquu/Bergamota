// Save states: the machine's state as bytes and back (docs/save-states.md).
// Each class with state lists its fields once, in a state(Archive &)
// method or a free state(Archive &, T &) function, and the same list
// writes and reads: an Archive is saving or loading. Plain data goes as
// its bytes; strings, containers, optionals, variants and paths field by
// field. Sections are marked, so a file that does not read back says where.

#ifndef RUNTIME_STATE_H
#define RUNTIME_STATE_H

#include <array>
#include <cstdint>
#include <cstring>
#include <deque>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace runtime {

class Archive;

template <class T>
concept MemberState = requires(T &t, Archive &a) { t.state(a); };
template <class T>
concept FreeState = requires(T &t, Archive &a) { state(a, t); };

namespace detail {
template <class T> struct is_vector : std::false_type {};
template <class T, class A> struct is_vector<std::vector<T, A>> : std::true_type {};
template <class T> struct is_deque : std::false_type {};
template <class T, class A> struct is_deque<std::deque<T, A>> : std::true_type {};
template <class T> struct is_optional : std::false_type {};
template <class T> struct is_optional<std::optional<T>> : std::true_type {};
template <class T> struct is_map : std::false_type {};
template <class K, class V, class C, class A> struct is_map<std::map<K, V, C, A>> : std::true_type {};
template <class K, class V, class H, class E, class A>
struct is_map<std::unordered_map<K, V, H, E, A>> : std::true_type {};
template <class T> struct is_set : std::false_type {};
template <class K, class C, class A> struct is_set<std::set<K, C, A>> : std::true_type {};
template <class T> struct is_pair : std::false_type {};
template <class A, class B> struct is_pair<std::pair<A, B>> : std::true_type {};
template <class T> struct is_array : std::false_type {};
template <class T, size_t N> struct is_array<std::array<T, N>> : std::true_type {};
template <class T> struct is_variant : std::false_type {};
template <class... T> struct is_variant<std::variant<T...>> : std::true_type {};
template <class T> struct is_string : std::false_type {};
template <class C, class R, class A> struct is_string<std::basic_string<C, R, A>> : std::true_type {};
} // namespace detail

class Archive {
public:
    // saving: bytes grows; loading: bytes is read from the start
    explicit Archive(bool loading) : loading(loading) {}
    const bool loading;
    std::vector<uint8_t> bytes;
    size_t at = 0;
    // a load that ran past the end or met the wrong mark: where
    std::string error;
    bool ok() const { return error.empty(); }

    void raw(void *p, size_t n) {
        if (!loading) {
            const auto *b = static_cast<const uint8_t *>(p);
            bytes.insert(bytes.end(), b, b + n);
            return;
        }
        if (!ok()) return;
        if (bytes.size() - at < n) {
            error = "the file ends early";
            std::memset(p, 0, n);
            return;
        }
        std::memcpy(p, bytes.data() + at, n);
        at += n;
    }

    // a section's name, checked when loading
    void mark(const char *name) {
        uint32_t h = 2166136261u;
        for (const char *c = name; *c; c++) h = (h ^ uint8_t(*c)) * 16777619u;
        uint32_t read = h;
        raw(&read, 4);
        if (loading && ok() && read != h) error = std::string("the section before ") + name + " does not read back";
    }

    // memory in pages of 4 KiB, the empty ones a bit only
    void pages(uint8_t *data, size_t size) {
        constexpr size_t PAGE = 0x1000;
        for (size_t o = 0; o < size; o += PAGE) {
            const size_t n = std::min(PAGE, size - o);
            uint8_t used = 0;
            if (!loading) {
                for (size_t i = 0; i < n && !used; i += 8) {
                    uint64_t w = 0;
                    std::memcpy(&w, data + o + i, std::min<size_t>(8, n - i));
                    used = w != 0;
                }
            }
            raw(&used, 1);
            if (used) raw(data + o, n);
            else if (loading) std::memset(data + o, 0, n);
        }
    }

    template <class T> Archive &operator()(T &v) {
        if constexpr (MemberState<T>) {
            v.state(*this);
        } else if constexpr (FreeState<T>) {
            state(*this, v);
        } else if constexpr (std::is_same_v<T, std::filesystem::path>) {
            std::string s = v.generic_string();
            (*this)(s);
            if (loading) v = std::filesystem::path(s);
        } else if constexpr (detail::is_string<T>::value) {
            uint64_t n = v.size();
            raw(&n, 8);
            if (loading) v.resize(ok() ? n : 0);
            raw(v.data(), v.size() * sizeof(typename T::value_type));
        } else if constexpr (std::is_same_v<T, std::vector<bool>>) {
            uint64_t n = v.size();
            raw(&n, 8);
            if (loading) v.assign(ok() ? n : 0, false);
            for (size_t i = 0; i < v.size(); i++) {
                uint8_t b = v[i];
                raw(&b, 1);
                if (loading) v[i] = b;
            }
        } else if constexpr (detail::is_vector<T>::value || detail::is_deque<T>::value) {
            uint64_t n = v.size();
            raw(&n, 8);
            if (loading) v.resize(ok() ? n : 0);
            using E = typename T::value_type;
            if constexpr (detail::is_vector<T>::value && std::is_trivially_copyable_v<E> && !MemberState<E> &&
                          !FreeState<E>)
                raw(v.data(), v.size() * sizeof(E));
            else
                for (auto &e : v) (*this)(e);
        } else if constexpr (detail::is_optional<T>::value) {
            uint8_t has = v.has_value();
            raw(&has, 1);
            if (loading) {
                if (has) v.emplace();
                else v.reset();
            }
            if (v) (*this)(*v);
        } else if constexpr (detail::is_map<T>::value) {
            uint64_t n = v.size();
            raw(&n, 8);
            if (!loading) {
                for (auto &[k, e] : v) {
                    auto key = k;
                    (*this)(key)(e);
                }
            } else {
                v.clear();
                for (uint64_t i = 0; i < n && ok(); i++) {
                    typename T::key_type key{};
                    (*this)(key);
                    (*this)(v[key]);
                }
            }
        } else if constexpr (detail::is_set<T>::value) {
            uint64_t n = v.size();
            raw(&n, 8);
            if (!loading) {
                for (auto k : v) (*this)(k);
            } else {
                v.clear();
                for (uint64_t i = 0; i < n && ok(); i++) {
                    typename T::key_type key{};
                    (*this)(key);
                    v.insert(key);
                }
            }
        } else if constexpr (detail::is_pair<T>::value) {
            (*this)(v.first)(v.second);
        } else if constexpr ((detail::is_array<T>::value || std::is_array_v<T>) && !std::is_trivially_copyable_v<T>) {
            for (auto &e : v) (*this)(e);
        } else if constexpr (detail::is_variant<T>::value) {
            uint32_t index = uint32_t(v.index());
            raw(&index, 4);
            if (loading) emplace(v, index, std::make_index_sequence<std::variant_size_v<T>>{});
            std::visit([this](auto &e) { (*this)(e); }, v);
        } else {
            static_assert(std::is_trivially_copyable_v<T>, "a type with no state() of its own");
            raw(&v, sizeof v);
        }
        return *this;
    }

private:
    template <class V, size_t... I> void emplace(V &v, uint32_t index, std::index_sequence<I...>) {
        if (index >= sizeof...(I)) {
            if (ok()) error = "a variant's kind is out of range";
            return;
        }
        ((I == index ? (void)v.template emplace<I>() : (void)0), ...);
    }
};

} // namespace runtime

#endif
