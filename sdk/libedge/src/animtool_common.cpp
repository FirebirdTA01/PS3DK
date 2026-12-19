// libedgeanimtool: messages, names, files, arguments, and mathematics of joints.
#include "animtool.h"
#include <edge/libedgeanimtool/libedgeanimtool_argparser.h>
#include <edge/libedgeanimtool/libedgeanimtool_hashlist.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>

using namespace ps3dk_animtool;

namespace {

LoggingFunc log_functions[3];               // information, warning, error

int log_to(int level, const char *format, va_list args)
{
    return log_functions[level] ? log_functions[level](format, args) : vfprintf(level == 2 ? stderr : stdout, format, args);
}

LoggingFunc exchange(int level, LoggingFunc with)
{
    std::swap(log_functions[level], with);
    return with;
}

EdgeAnimNameHashFunc hash_function;
bool clash_is_error;
HashList &names()
{
    static HashList list;
    return list;
}

} // namespace

void ps3dk_animtool::fail(const char *format, ...)
{
    char text[400];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);
    LogError("libedgeanimtool: %s\n", text);
    throw std::runtime_error(text);
}

namespace Edge {
namespace Tools {

#define LOG(name, level) \
    int name(const char *msg, ...) \
    { \
        va_list args; \
        va_start(args, msg); \
        const int result = log_to(level, msg, args); \
        va_end(args); \
        return result; \
    }
LOG(LogInfo, 0)
LOG(LogWarning, 1)
LOG(LogError, 2)
LoggingFunc SetInfoLoggingFunc(LoggingFunc f) { return exchange(0, f); }
LoggingFunc SetWarningLoggingFunc(LoggingFunc f) { return exchange(1, f); }
LoggingFunc SetErrorLoggingFunc(LoggingFunc f) { return exchange(2, f); }

// ---- Names --------------------------------------------------------------------------

unsigned int GenerateNameHash(const char *name)
{
    const unsigned int value = hash_function ? hash_function(name) : edgeAnimGenerateNameHash(name);
    std::vector<HashListEntry> &list = names().m_HashListEntries;
    for (const HashListEntry &e : list) {
        if (e.m_hashValue != value) continue;
        if (e.m_hashString == name) return value;
        if (clash_is_error) fail("the names \"%s\" and \"%s\" have the same number", e.m_hashString.c_str(), name);
    }
    list.emplace_back(value, name);
    return value;
}
unsigned int GenerateNameHash(const std::string &name) { return GenerateNameHash(name.c_str()); }
const HashList &GetNameHashList() { return names(); }
void SetNameHashClashError(bool is_error) { clash_is_error = is_error; }

EdgeAnimNameHashFunc SetNameHashFunc(EdgeAnimNameHashFunc f)
{
    if (f != hash_function) names().m_HashListEntries.clear();
    std::swap(f, hash_function);
    return f;
}

// ---- Bits and files -----------------------------------------------------------------

void BitStream::Write(uint64_t data, unsigned int bits)
{
    if (bits > 64) fail("BitStream::Write: %u bits", bits);
    while (bits > 0) {
        if (!m_curBitCount) m_buffer.push_back(0);
        const unsigned int n = std::min(bits, 8 - m_curBitCount);
        bits -= n;
        m_buffer.back() = (unsigned char)(m_buffer.back() | (data >> bits & ((1u << n) - 1)) << (8 - m_curBitCount - n));
        m_curBitCount = (m_curBitCount + n) & 7;
    }
}

FileWriter::FileWriter(const std::string &name, bool big)
    : m_pStream(new std::ofstream(name.c_str(), std::ios::binary)), m_bigEndian(big), m_streamOwner(true)
{
    if (*m_pStream) return;
    delete m_pStream;
    fail("cannot write %s", name.c_str());
}
FileWriter::FileWriter(std::ostream *stream, bool big) : m_pStream(stream), m_bigEndian(big), m_streamOwner(false)
{
    if (!stream) fail("FileWriter: no stream");
}
FileWriter::~FileWriter()
{
    if (m_streamOwner) delete m_pStream;
}
void FileWriter::Close()
{
    if (!m_streamOwner) return;
    m_pStream->flush();
    const bool good = m_pStream->good();
    delete m_pStream;
    m_pStream = nullptr;
    m_streamOwner = false;
    if (!good) fail("cannot write all data of a file");
}

void FileWriter::WriteBytes(const void *data, size_t size)
{
    if (!m_pStream || !m_pStream->write((const char *)data, (std::streamsize)size)) fail("cannot write to a file");
}
long FileWriter::GetPos() { return m_pStream ? (long)std::streamoff(m_pStream->tellp()) : -1; }
void FileWriter::Align(unsigned int alignment)
{
    const long at = GetPos();
    if (at < 0 || !alignment) fail("cannot align a file");
    for (uint32_t i = (uint32_t)at; i % alignment; ++i) Write((uint8_t)0);
}
void FileWriter::Label(const std::string &label, unsigned int alignment)
{
    Align(alignment);
    m_labels[label] = GetPos();
}
long FileWriter::GetLabelOffset(const std::string &label)
{
    const auto found = m_labels.find(label);
    return found == m_labels.end() ? -1 : found->second;
}
void FileWriter::AddOffset(OffsetDef::Type type, const std::string &label, const std::string &from)
{
    m_offsets.push_back({ type, label, from, GetPos() });
    if (type == OffsetDef::kOfs16) Write((uint16_t)0);
    else Write((uint32_t)0);
}
void FileWriter::WriteOffset16(const std::string &label, const std::string &from) { AddOffset(OffsetDef::kOfs16, label, from); }
void FileWriter::WriteOffset32(const std::string &label, const std::string &from) { AddOffset(OffsetDef::kOfs32, label, from); }

void FileWriter::PatchOffsets()
{
    const long end = GetPos();
    for (const OffsetDef &o : m_offsets) {
        const long to = GetLabelOffset(o.m_label), from = o.m_labelRelativeTo.empty() ? o.m_posOffset : GetLabelOffset(o.m_labelRelativeTo);
        const long distance = to < 0 || from < 0 ? 0 : to - from;
        m_pStream->seekp(o.m_posOffset);
        if (o.m_type == OffsetDef::kOfs16) {
            if (distance != (int16_t)distance) fail("the offset to %s needs more than 16 bits", o.m_label.c_str());
            Write((int16_t)distance);
        } else {
            Write((int32_t)distance);
        }
    }
    m_offsets.clear();
    m_pStream->seekp(end);
    if (!*m_pStream) fail("cannot write the offsets of a file");
}

std::string FileWriter::GetUUID()
{
    static uint64_t state = (uint64_t)time(nullptr) << 20 ^ (uint64_t)(uintptr_t)&state ^ (uint64_t)clock();
    uint64_t part[2];
    for (uint64_t &p : part) {              // splitmix64: no number comes twice
        p = state += 0x9e3779b97f4a7c15u;
        p = (p ^ p >> 30) * 0xbf58476d1ce4e5b9u;
        p = (p ^ p >> 27) * 0x94d049bb133111ebu;
        p ^= p >> 31;
    }
    char text[40];
    snprintf(text, sizeof text, "%08x-%04x-4%03x-%04x-%04x%08x", (unsigned)(part[0] >> 32), (unsigned)(part[0] >> 16 & 0xffff),
             (unsigned)(part[0] & 0xfff), (unsigned)(part[1] >> 48 & 0x3fff) | 0x8000u, (unsigned)(part[1] >> 32 & 0xffff), (unsigned)part[1]);
    return text;
}

void WriteBitStreamToFile(BitStream &bits, FileWriter &file)
{
    for (size_t i = 0; i < bits.GetBufferSize(); ++i) file.Write((uint8_t)bits.GetByte((unsigned)i));
}

void CustomDataTable::ExportData(FileWriter &file) const
{
    const uint32_t count = (uint32_t)m_CustomDataEntries.size();
    const std::string id = FileWriter::GetUUID();
    const auto label = [&](const char *what, uint32_t i) { return id + what + std::to_string(i); };
    file.Align(16);
    file.Write(count);
    for (const char *what : { "hash", "size", "entry" }) file.WriteOffset32(label(what, 0));
    file.Label(label("hash", 0));
    for (const CustomDataTableEntry *e : m_CustomDataEntries) file.Write((uint32_t)e->GetHashValue());
    file.Label(label("size", 0));
    for (uint32_t i = 0; i < count; ++i) file.WriteOffset32(label("end", i), label("data", i));
    file.Label(label("entry", 0));
    for (uint32_t i = 0; i < count; ++i) file.WriteOffset32(label("data", i));
    for (uint32_t i = 0; i < count; ++i) {
        const unsigned int alignment = m_CustomDataEntries[i]->GetDataAlignment();
        file.Label(label("data", i), alignment);
        m_CustomDataEntries[i]->ExportData(file);
        file.Label(label("end", i));
        file.Align(alignment);
    }
    file.PatchOffsets();
}
unsigned int CustomDataTable::GetHashValue() const { return GenerateNameHash("CustomDataTable"); }
void ExportCustomDataTable(FileWriter &file, void *table)
{
    if (!table) fail("ExportCustomDataTable: no table");
    static_cast<const CustomDataTable *>(table)->ExportData(file);
}

// ---- Arguments ----------------------------------------------------------------------

void ArgParser::AddToken(std::string name, int count) { m_tokens["-" + name] = count; }
bool ArgParser::ParseArguments(int argc, char *argv[])
{
    for (int i = 1; i < argc;) {
        const auto token = m_tokens.find(argv[i]);
        if (token == m_tokens.end() || argc - i - 1 < token->second) return false;
        m_args[token->first].assign(argv + i + 1, argv + i + 1 + token->second);
        i += 1 + token->second;
    }
    return true;
}
bool ArgParser::ArgumentExists(std::string name) { return m_args.count("-" + name) != 0; }
std::string ArgParser::GetSubArgument(std::string name, int index)
{
    const auto found = m_args.find("-" + name);
    return found == m_args.end() || index < 0 || index >= (int)found->second.size() ? std::string() : found->second[(size_t)index];
}

// ---- Joints -------------------------------------------------------------------------

uint64_t CompressQuat(const float *q)
{
    int drop = 0;
    for (int i = 1; i < 4; ++i)
        if (std::fabs(q[i]) > std::fabs(q[drop])) drop = i;
    uint64_t bits = q[drop] < 0;
    for (int i = 0; i < 4; ++i)
        if (i != drop) bits = bits << 15 | (uint64_t)std::clamp(std::lround(q[i] * (32767 / std::sqrt(2.0))) + 16383, 0l, 32767l);
    return bits << 2 | (uint64_t)drop;
}

void DecompressQuat(float *to, uint64_t bits)
{
    const int drop = (int)(bits & 3);
    float left = 1;
    for (int i = 0, shift = 32; i < 4; ++i) {
        if (i == drop) continue;
        to[i] = (float)((int)(bits >> shift & 32767) - 16383) * (float)(std::sqrt(2.0) / 32767);
        left -= to[i] * to[i];
        shift -= 15;
    }
    to[drop] = std::sqrt(std::max(left, 0.0f)) * (bits >> 47 & 1 ? -1.0f : 1.0f);
}

float FloatAbsError(const float *a, const float *b) { return std::fabs(*a - *b); }
float VecAbsError(const float *a, const float *b)
{
    float worst = 0;
    for (int i = 0; i < 4; ++i) worst = std::max(worst, std::fabs(a[i] - b[i]));
    return worst;
}
float QuatAbsError(const float *a, const float *b)
{
    const float other[4] = { -b[0], -b[1], -b[2], -b[3] };
    return std::min(VecAbsError(a, b), VecAbsError(a, other));
}

Joint MatrixToJoint(const float *m)
{
    double axis[3][3], length[3];
    for (int i = 0; i < 3; ++i)
        for (int k = 0; k < 3; ++k) axis[i][k] = m[4 * i + k];
    const double (&a)[3][3] = axis;
    const double volume = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                          a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    // Right angles: each axis without its share of those before.
    for (int i = 0; i < 3; ++i) {
        length[i] = std::sqrt(axis[i][0] * axis[i][0] + axis[i][1] * axis[i][1] + axis[i][2] * axis[i][2]);
        for (int b = 0; b < i; ++b) {
            const double share = axis[i][0] * axis[b][0] + axis[i][1] * axis[b][1] + axis[i][2] * axis[b][2];
            for (int k = 0; k < 3; ++k) axis[i][k] -= share * axis[b][k];
        }
        const double n = std::sqrt(axis[i][0] * axis[i][0] + axis[i][1] * axis[i][1] + axis[i][2] * axis[i][2]);
        if (!(n > 1e-12 * length[i]) || !std::isfinite(n)) fail("MatrixToJoint: the matrix has no inverse");
        for (int k = 0; k < 3; ++k) axis[i][k] /= n;
    }
    if (volume < 0) {
        length[2] = -length[2];
        for (double &k : axis[2]) k = -k;
    }
    // The largest component first: it divides the others.
    const double x = axis[0][0], y = axis[1][1], z = axis[2][2];
    const double four[4] = { 1 + x - y - z, 1 - x + y - z, 1 - x - y + z, 1 + x + y + z };
    const int big = (int)(std::max_element(four, four + 4) - four);
    const double whole = std::sqrt(four[big]) / 2, part = 1 / (4 * whole);
    const double yz = axis[1][2], zy = axis[2][1], zx = axis[2][0], xz = axis[0][2], xy = axis[0][1], yx = axis[1][0];
    double q[4];
    q[3] = big == 3 ? whole : (big == 0 ? yz - zy : big == 1 ? zx - xz : xy - yx) * part;
    q[0] = big == 0 ? whole : (big == 3 ? yz - zy : big == 1 ? xy + yx : zx + xz) * part;
    q[1] = big == 1 ? whole : (big == 3 ? zx - xz : big == 0 ? xy + yx : yz + zy) * part;
    q[2] = big == 2 ? whole : (big == 3 ? xy - yx : big == 0 ? zx + xz : yz + zy) * part;
    Joint j;
    for (unsigned i = 0; i < 4; ++i) {
        j.m_rotation[i] = (float)q[i];
        j.m_translation[i] = i < 3 ? m[12 + i] : 1;
        j.m_scale[i] = i < 3 ? (float)length[i] : 1;
    }
    return j;
}

} // namespace Tools
} // namespace Edge

// ---- Files in memory ----------------------------------------------------------------

void ps3dk_animtool::Image::f32(float x)
{
    uint32_t bits;
    memcpy(&bits, &x, 4);
    u32(bits);
}
float ps3dk_animtool::View::f32(uint32_t place) const
{
    const uint32_t bits = u32(place);
    float x;
    memcpy(&x, &bits, 4);
    return x;
}

uint32_t ps3dk_animtool::add_custom_data(Image &file, uint32_t offset, const BitStream &stream, CustomDataCallback callback, void *data)
{
    std::vector<uint8_t> bytes;
    if (callback) {
        std::stringstream text(std::ios::in | std::ios::out | std::ios::binary);
        FileWriter writer(&text, file.big);
        callback(writer, data);
        writer.PatchOffsets();
        const std::string s = text.str();
        bytes.assign(s.begin(), s.end());
    } else {
        for (size_t i = 0; i < stream.GetBufferSize(); ++i) bytes.push_back(stream.GetByte((unsigned)i));
    }
    if (bytes.empty()) return 0;
    file.pad(16);
    file.offset_to_here(offset);
    const uint32_t from = file.at();
    file.add(bytes);
    file.pad(16);
    return file.at() - from;
}

void ps3dk_animtool::write_file(const std::string &name, std::ostream *stream, const Image &file)
{
    std::ofstream own;
    if (!stream) {
        own.open(name.c_str(), std::ios::binary);
        stream = &own;
    }
    stream->write((const char *)file.data.data(), (std::streamsize)file.data.size());
    stream->flush();
    if (!*stream) fail("cannot write %s", name.c_str());
}
