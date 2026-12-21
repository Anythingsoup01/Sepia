#include "EPUB/Zip.h"

#include <zlib.h>

#include <cstdint>
#include <cstring>

namespace EPUB {

// Unpacked files bigger than this aren't read: a damaged or hostile archive
// could claim anything.
static constexpr uint32_t MaxSize = 512u * 1024 * 1024;

static uint16_t U16(const std::string &b, size_t at) {
  return at + 2 <= b.size() ? static_cast<uint16_t>(
                                  static_cast<uint8_t>(b[at]) |
                                  (static_cast<uint8_t>(b[at + 1]) << 8))
                            : 0;
}
static uint32_t U32(const std::string &b, size_t at) {
  return U16(b, at) | (static_cast<uint32_t>(U16(b, at + 2)) << 16);
}

bool Zip::Open(std::string bytes) {
  m_Bytes = std::move(bytes);
  m_Entries.clear();
  m_Order.clear();
  const std::string &b = m_Bytes;
  if (b.size() < 22)
    return false;
  // The end record, within the last 64 KB (after a comment, perhaps).
  size_t end = std::string::npos;
  const size_t lowest = b.size() > 65557 ? b.size() - 65557 : 0;
  for (size_t at = b.size() - 22 + 1; at-- > lowest;)
    if (U32(b, at) == 0x06054b50) {
      end = at;
      break;
    }
  if (end == std::string::npos)
    return false;
  const uint16_t count = U16(b, end + 10);
  size_t at = U32(b, end + 16);
  for (uint16_t i = 0; i < count; ++i) {
    if (at + 46 > b.size() || U32(b, at) != 0x02014b50)
      return false;
    Entry entry;
    entry.Method = U16(b, at + 10);
    entry.Crc = U32(b, at + 16);
    entry.Packed = U32(b, at + 20);
    entry.Size = U32(b, at + 24);
    const uint16_t nameLength = U16(b, at + 28);
    const uint16_t extra = U16(b, at + 30), comment = U16(b, at + 32);
    entry.Header = U32(b, at + 42);
    if (at + 46 + nameLength > b.size())
      return false;
    std::string name = b.substr(at + 46, nameLength);
    if (!m_Entries.count(name))
      m_Order.push_back(name);
    m_Entries[name] = entry;
    at += 46 + nameLength + extra + comment;
  }
  return !m_Entries.empty();
}

std::optional<std::string> Zip::Read(const std::string &name) const {
  auto it = m_Entries.find(name);
  if (it == m_Entries.end())
    return std::nullopt;
  const Entry &e = it->second;
  const std::string &b = m_Bytes;
  size_t data = 0;
  if (e.Size > MaxSize || !DataAt(e, data))
    return std::nullopt;
  if (e.Method == 0)
    return b.substr(data, e.Packed);
  if (e.Method != 8)
    return std::nullopt;
  std::string out(e.Size, '\0');
  z_stream z{};
  if (inflateInit2(&z, -MAX_WBITS) != Z_OK)
    return std::nullopt;
  z.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(b.data() + data));
  z.avail_in = e.Packed;
  z.next_out = reinterpret_cast<Bytef *>(out.data());
  z.avail_out = e.Size;
  const int result = inflate(&z, Z_FINISH);
  inflateEnd(&z);
  if (result != Z_STREAM_END)
    return std::nullopt;
  out.resize(z.total_out);
  return out;
}

bool Zip::DataAt(const Entry &e, size_t &data) const {
  const std::string &b = m_Bytes;
  if (size_t(e.Header) + 30 > b.size() || U32(b, e.Header) != 0x04034b50)
    return false;
  data = size_t(e.Header) + 30 + U16(b, e.Header + 26) + U16(b, e.Header + 28);
  return data + e.Packed <= b.size();
}

bool Zip::Raw(const std::string &name, ZipRaw &out) const {
  auto it = m_Entries.find(name);
  size_t data = 0;
  if (it == m_Entries.end() || !DataAt(it->second, data))
    return false;
  const Entry &e = it->second;
  out.Method = e.Method;
  out.Crc = e.Crc;
  out.Size = e.Size;
  out.Packed = std::string_view(m_Bytes).substr(data, e.Packed);
  return true;
}

// ---------------------------------------------------------------------------
// Writing

static void Put16(std::string &out, uint32_t v) {
  out += static_cast<char>(v & 0xFF);
  out += static_cast<char>((v >> 8) & 0xFF);
}
static void Put32(std::string &out, uint32_t v) {
  Put16(out, v & 0xFFFF);
  Put16(out, v >> 16);
}

void ZipWriter::Add(const std::string &name, const std::string &data,
                    bool compress) {
  const uint32_t crc = static_cast<uint32_t>(
      crc32(0, reinterpret_cast<const Bytef *>(data.data()),
            static_cast<uInt>(data.size())));
  if (compress && data.size() > 64) {
    z_stream z{};
    if (deflateInit2(&z, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8,
                     Z_DEFAULT_STRATEGY) == Z_OK) {
      std::string packed(deflateBound(&z, static_cast<uLong>(data.size())), '\0');
      z.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(data.data()));
      z.avail_in = static_cast<uInt>(data.size());
      z.next_out = reinterpret_cast<Bytef *>(packed.data());
      z.avail_out = static_cast<uInt>(packed.size());
      const int result = deflate(&z, Z_FINISH);
      packed.resize(z.total_out);
      deflateEnd(&z);
      if (result == Z_STREAM_END && packed.size() < data.size()) {
        Write(name, 8, crc, static_cast<uint32_t>(data.size()), packed);
        return;
      }
    }
  }
  Write(name, 0, crc, static_cast<uint32_t>(data.size()), data);
}

void ZipWriter::AddRaw(const std::string &name, const ZipRaw &raw) {
  Write(name, raw.Method, raw.Crc, raw.Size, raw.Packed);
}

void ZipWriter::Write(const std::string &name, uint16_t method, uint32_t crc,
                      uint32_t size, std::string_view packed) {
  if (m_Out.size() + packed.size() + name.size() + 64 > 0xFFFFFFF0ull ||
      m_Count == 0xFFFF || name.size() > 0xFFFF) {
    m_TooBig = true;
    return;
  }
  const uint32_t offset = static_cast<uint32_t>(m_Out.size());
  // 0x0800: names are UTF-8. The time is left at 1980, as for files
  // written the same every time.
  const uint16_t flags = 0x0800, time = 0, date = (0 << 9) | (1 << 5) | 1;
  Put32(m_Out, 0x04034b50);
  Put16(m_Out, 20), Put16(m_Out, flags), Put16(m_Out, method);
  Put16(m_Out, time), Put16(m_Out, date);
  Put32(m_Out, crc), Put32(m_Out, static_cast<uint32_t>(packed.size())), Put32(m_Out, size);
  Put16(m_Out, static_cast<uint32_t>(name.size())), Put16(m_Out, 0);
  m_Out += name;
  m_Out.append(packed.data(), packed.size());

  std::string &d = m_Directory;
  Put32(d, 0x02014b50);
  Put16(d, 20), Put16(d, 20), Put16(d, flags), Put16(d, method);
  Put16(d, time), Put16(d, date);
  Put32(d, crc), Put32(d, static_cast<uint32_t>(packed.size())), Put32(d, size);
  Put16(d, static_cast<uint32_t>(name.size())), Put16(d, 0), Put16(d, 0);
  Put16(d, 0), Put16(d, 0), Put32(d, 0), Put32(d, offset);
  d += name;
  ++m_Count;
}

bool ZipWriter::Finish(std::string &out) {
  if (m_TooBig || m_Out.size() + m_Directory.size() > 0xFFFFFFF0ull)
    return false;
  const uint32_t start = static_cast<uint32_t>(m_Out.size());
  out = std::move(m_Out);
  out += m_Directory;
  Put32(out, 0x06054b50);
  Put16(out, 0), Put16(out, 0), Put16(out, m_Count), Put16(out, m_Count);
  Put32(out, static_cast<uint32_t>(m_Directory.size())), Put32(out, start);
  Put16(out, 0);
  m_Out.clear();
  m_Directory.clear();
  return true;
}

} // namespace EPUB
