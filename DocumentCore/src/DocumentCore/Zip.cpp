#include "DocumentCore/Zip.h"

#include <algorithm>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include <cerrno>

#include <cstdint>
#include <cstring>

namespace DocumentCore {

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

Zip::~Zip() { Close(); }

void Zip::Close() {
  if (m_File >= 0)
    close(m_File);
  m_File = -1;
  m_Size = 0;
  m_Entries.clear();
  m_Folded.clear();
  m_Order.clear();
}

static std::string Folded(std::string name) {
  for (char &c : name)
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c - 'A' + 'a');
  return name;
}

bool Zip::ReadAt(uint64_t offset, size_t length, std::string &out) const {
  if (m_File < 0 || offset > m_Size || length > m_Size - offset)
    return false;
  out.resize(length);
  size_t done = 0;
  while (done < length) {
    const ssize_t n = pread(m_File, out.data() + done, length - done,
                            static_cast<off_t>(offset + done));
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      return false; // Shortened since it was opened, say
    done += static_cast<size_t>(n);
  }
  return true;
}

bool Zip::Open(const std::filesystem::path &path) {
  Close();
  m_File = open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (m_File < 0)
    return false;
  struct stat st {};
  if (fstat(m_File, &st) != 0 || !S_ISREG(st.st_mode)) {
    Close();
    return false;
  }
  m_Size = static_cast<uint64_t>(st.st_size);
  if (m_Size < 22) {
    Close();
    return false;
  }
  // The end record, within the last 64 KB (after a comment, perhaps).
  const uint64_t tailStart = m_Size > 65557 ? m_Size - 65557 : 0;
  std::string tail;
  if (!ReadAt(tailStart, static_cast<size_t>(m_Size - tailStart), tail)) {
    Close();
    return false;
  }
  size_t end = std::string::npos;
  for (size_t at = tail.size() - 22 + 1; at-- > 0;)
    if (U32(tail, at) == 0x06054b50) {
      end = at;
      break;
    }
  if (end == std::string::npos) {
    Close();
    return false;
  }
  const uint16_t count = U16(tail, end + 10);
  // The central directory: every file's name and where it is.
  std::string b;
  if (!ReadAt(U32(tail, end + 16), U32(tail, end + 12), b)) {
    Close();
    return false;
  }
  size_t at = 0;
  for (uint16_t i = 0; i < count; ++i) {
    if (at + 46 > b.size() || U32(b, at) != 0x02014b50) {
      Close();
      return false;
    }
    Entry entry;
    entry.Method = U16(b, at + 10);
    entry.Crc = U32(b, at + 16);
    entry.Packed = U32(b, at + 20);
    entry.Size = U32(b, at + 24);
    const uint16_t nameLength = U16(b, at + 28);
    const uint16_t extra = U16(b, at + 30), comment = U16(b, at + 32);
    entry.Header = U32(b, at + 42);
    if (at + 46 + nameLength > b.size()) {
      Close();
      return false;
    }
    std::string name = b.substr(at + 46, nameLength);
    // Some programs on Windows write its separators.
    std::replace(name.begin(), name.end(), '\\', '/');
    // ZIP64: what doesn't fit in 32 bits (or needn't have been put there)
    // is after the name.
    for (size_t x = at + 46 + nameLength, last = std::min(b.size(), x + extra); x + 4 <= last; x += 4 + U16(b, x + 2)) {
      if (U16(b, x) != 1)
        continue;
      size_t field = x + 4;
      for (uint32_t *value : {&entry.Size, &entry.Packed, &entry.Header})
        if (*value == 0xFFFFFFFF && field + 8 <= last) {
          if (U32(b, field + 4) == 0)
            *value = U32(b, field);
          field += 8;
        }
      break;
    }
    if (!m_Entries.count(name))
      m_Order.push_back(name);
    m_Entries[name] = entry;
    m_Folded.emplace(Folded(name), name);
    at += 46 + nameLength + extra + comment;
  }
  // Some programs write folders as empty files with the folder's name. Those
  // aren't files, and copied to another archive they stop LibreOffice from
  // opening it.
  std::erase_if(m_Order, [this](const std::string &name) {
    const auto it = m_Entries.find(name);
    const auto inside = m_Entries.lower_bound(name + "/");
    if (it->second.Size != 0 || inside == m_Entries.end() || !inside->first.starts_with(name + "/"))
      return false;
    m_Folded.erase(Folded(name));
    m_Entries.erase(it);
    return true;
  });
  if (m_Entries.empty()) {
    Close();
    return false;
  }
  return true;
}

const Zip::Entry *Zip::Find(const std::string &name) const {
  auto it = m_Entries.find(name);
  if (it == m_Entries.end())
    if (auto folded = m_Folded.find(Folded(name)); folded != m_Folded.end())
      it = m_Entries.find(folded->second);
  return it == m_Entries.end() ? nullptr : &it->second;
}

std::optional<std::string> Zip::Read(const std::string &name) const {
  const Entry *found = Find(name);
  if (!found)
    return std::nullopt;
  const Entry &e = *found;
  uint64_t data = 0;
  std::string packed;
  if (e.Size > MaxSize || !DataAt(e, data) || !ReadAt(data, e.Packed, packed))
    return std::nullopt;
  if (e.Method == 0)
    return packed;
  if (e.Method != 8)
    return std::nullopt;
  std::string out(e.Size, '\0');
  z_stream z{};
  if (inflateInit2(&z, -MAX_WBITS) != Z_OK)
    return std::nullopt;
  z.next_in = reinterpret_cast<Bytef *>(packed.data());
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

bool Zip::DataAt(const Entry &e, uint64_t &data) const {
  std::string header;
  if (!ReadAt(e.Header, 30, header) || U32(header, 0) != 0x04034b50)
    return false;
  data = uint64_t(e.Header) + 30 + U16(header, 26) + U16(header, 28);
  return data + e.Packed <= m_Size;
}

bool Zip::Raw(const std::string &name, ZipRaw &out) const {
  const Entry *found = Find(name);
  uint64_t data = 0;
  if (!found || !DataAt(*found, data))
    return false;
  const Entry &e = *found;
  out.Method = e.Method;
  out.Crc = e.Crc;
  out.Size = e.Size;
  return ReadAt(data, e.Packed, out.Packed);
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

} // namespace DocumentCore
