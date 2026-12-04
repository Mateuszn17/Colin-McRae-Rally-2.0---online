// Little-endian serialization for the client <-> server protocol.
// Portable C++17 (no Windows headers): shared by cmr2net (32-bit game DLL),
// the server and later OpenCMR2.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace cmr2 {

using Bytes = std::vector<uint8_t>;

// 16 raw bytes, same memory layout as a Windows GUID.
struct Guid {
    uint8_t b[16] = {};
    bool operator==(const Guid &o) const { return std::memcmp(b, o.b, 16) == 0; }
    bool operator!=(const Guid &o) const { return !(*this == o); }
    bool IsNull() const { return *this == Guid(); }
};

class Writer {
public:
    void U8(uint8_t v) { m_out.push_back(v); }
    void U16(uint16_t v)
    {
        U8(uint8_t(v));
        U8(uint8_t(v >> 8));
    }
    void U32(uint32_t v)
    {
        U16(uint16_t(v));
        U16(uint16_t(v >> 16));
    }
    void Raw(const void *data, size_t size)
    {
        const uint8_t *p = static_cast<const uint8_t *>(data);
        m_out.insert(m_out.end(), p, p + size);
    }
    void Id(const Guid &g) { Raw(g.b, 16); }
    // u8 length + bytes (strings are clamped by the protocol before writing).
    void Str(const std::string &s)
    {
        size_t n = s.size() < 255 ? s.size() : 255;
        U8(uint8_t(n));
        Raw(s.data(), n);
    }
    // u32 length + bytes.
    void Blob(const void *data, size_t size)
    {
        U32(uint32_t(size));
        Raw(data, size);
    }
    void Blob(const Bytes &b) { Blob(b.data(), b.size()); }
    Bytes &Out() { return m_out; }

private:
    Bytes m_out;
};

// Reads until the first error; after that every getter returns zero/empty and Ok() is false.
class Reader {
public:
    Reader(const uint8_t *data, size_t size) : m_p(data), m_end(data + size) {}
    explicit Reader(const Bytes &b) : Reader(b.data(), b.size()) {}

    bool Ok() const { return m_ok; }
    bool AtEnd() const { return m_p == m_end; }
    size_t Left() const { return size_t(m_end - m_p); }

    uint8_t U8()
    {
        if (!Need(1))
            return 0;
        return *m_p++;
    }
    uint16_t U16()
    {
        uint16_t lo = U8();
        return uint16_t(lo | (uint16_t(U8()) << 8));
    }
    uint32_t U32()
    {
        uint32_t lo = U16();
        return lo | (uint32_t(U16()) << 16);
    }
    Guid Id()
    {
        Guid g;
        if (Need(16)) {
            std::memcpy(g.b, m_p, 16);
            m_p += 16;
        }
        return g;
    }
    std::string Str()
    {
        size_t n = U8();
        if (!Need(n))
            return {};
        std::string s(reinterpret_cast<const char *>(m_p), n);
        m_p += n;
        return s;
    }
    Bytes Blob(size_t maxSize)
    {
        uint32_t n = U32();
        if (n > maxSize) {
            m_ok = false;
            return {};
        }
        if (!Need(n))
            return {};
        Bytes b(m_p, m_p + n);
        m_p += n;
        return b;
    }

private:
    bool Need(size_t n)
    {
        if (!m_ok || size_t(m_end - m_p) < n) {
            m_ok = false;
            return false;
        }
        return true;
    }
    const uint8_t *m_p;
    const uint8_t *m_end;
    bool m_ok = true;
};

} // namespace cmr2
