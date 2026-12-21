#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Reading files out of a zip archive (an EPUB is one), held in memory, and
// writing one.
namespace EPUB {

// A file in an archive as it's stored, for copying it to another without
// unpacking it.
struct ZipRaw {
  uint16_t Method = 0;
  uint32_t Crc = 0, Size = 0;
  std::string_view Packed;
};

class Zip {
public:
  // False if bytes isn't a zip archive this can read.
  bool Open(std::string bytes);
  bool Has(const std::string &name) const { return m_Entries.count(name) > 0; }
  // A file's contents, unpacked; nothing if it isn't there or is damaged.
  std::optional<std::string> Read(const std::string &name) const;
  // The files' names, in the order they're in the archive.
  const std::vector<std::string> &Names() const { return m_Order; }
  bool Raw(const std::string &name, ZipRaw &out) const;

private:
  struct Entry {
    uint16_t Method = 0; // 0 stored, 8 deflated
    uint32_t Crc = 0, Packed = 0, Size = 0;
    uint32_t Header = 0; // Offset of its local header
  };
  bool DataAt(const Entry &e, size_t &data) const;
  std::string m_Bytes;
  std::map<std::string, Entry> m_Entries;
  std::vector<std::string> m_Order;
};

// Builds an archive in memory. No ZIP64: the whole archive stays under
// 4 GB, which an e-book does.
class ZipWriter {
public:
  // compress false stores it as it is (an EPUB's "mimetype" must be).
  void Add(const std::string &name, const std::string &data, bool compress = true);
  void AddRaw(const std::string &name, const ZipRaw &raw);
  // False if it got too big.
  bool Finish(std::string &out);

private:
  void Write(const std::string &name, uint16_t method, uint32_t crc,
             uint32_t size, std::string_view packed);
  std::string m_Out, m_Directory;
  uint16_t m_Count = 0;
  bool m_TooBig = false;
};

} // namespace EPUB
