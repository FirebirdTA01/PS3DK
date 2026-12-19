// Inside libedgeanimtool.
#ifndef PS3DK_ANIMTOOL_H
#define PS3DK_ANIMTOOL_H

#include <edge/libedgeanimtool/libedgeanimtool_animation.h>
#include <edge/libedgeanimtool/libedgeanimtool_filewriter.h>
#include <edge/anim/edgeanim_common.h>
#include <sstream>

namespace ps3dk_animtool {

using namespace Edge::Tools;

enum Kind { ROTATION, TRANSLATION, SCALE, USER };
inline unsigned width(Kind kind) { return kind == ROTATION ? 4 : kind == USER ? 1 : 3; }

constexpr uint32_t align(uint32_t x, uint32_t to) { return (x + to - 1) / to * to; }

// LogError, then std::runtime_error.
[[noreturn]] void fail(const char *format, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;

// A file in memory.  The offsets of the formats count from their own place.
class Image {
public:
    std::vector<uint8_t> data;
    explicit Image(bool big_endian) : big(big_endian) {}
    uint32_t at() const { return (uint32_t)data.size(); }
    void pad(uint32_t to) { data.resize(align(at(), to)); }
    void number(uint64_t x, uint32_t bytes)
    {
        data.resize(data.size() + bytes);
        set(at() - bytes, x, bytes);
    }
    void u8(uint32_t x) { number(x, 1); }
    void u16(uint32_t x) { number(x, 2); }
    void u32(uint32_t x) { number(x, 4); }
    void f32(float x);
    void set(uint32_t place, uint64_t x, uint32_t bytes)
    {
        for (uint32_t i = 0; i < bytes; ++i) data[place + i] = (uint8_t)(x >> 8 * (big ? bytes - 1 - i : i));
    }
    void offset_to_here(uint32_t place) { set(place, at() - place, 4); }
    void add(const std::vector<uint8_t> &bytes) { data.insert(data.end(), bytes.begin(), bytes.end()); }
    const bool big;
};

// The data of the program, aligned to 16 bytes at both ends.  Returns its size; the
// field at OFFSET gets its place.
uint32_t add_custom_data(Image &file, uint32_t offset, const BitStream &stream, CustomDataCallback callback, void *data);
void write_file(const std::string &name, std::ostream *stream, const Image &file);

// A float at a time from a file in either byte order.
class View {
public:
    const uint8_t *const base;
    const bool big;
    uint64_t number(uint32_t place, uint32_t bytes) const
    {
        uint64_t x = 0;
        for (uint32_t i = 0; i < bytes; ++i) x = x << 8 | base[place + (big ? i : bytes - 1 - i)];
        return x;
    }
    uint32_t u16(uint32_t place) const { return (uint32_t)number(place, 2); }
    uint32_t u32(uint32_t place) const { return (uint32_t)number(place, 4); }
    float f32(uint32_t place) const;
    // Where an offset points to; 0: nothing.
    uint32_t target(uint32_t place) const { return u32(place) ? place + u32(place) : 0; }
};

struct Sample { const float *value; float tolerance; };

// The smallest description for values of one kind.
KeyframePackingSpec best_packing(Kind kind, const std::vector<Sample> &samples);

void put_packed(BitStream &to, Kind kind, const float *value, const KeyframePackingSpec &spec);

} // namespace ps3dk_animtool

#endif
