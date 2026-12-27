#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Reading files out of a zip archive (an EPUB is one), from the file as
// they're wanted, and writing one. EPUB books and Office files are zips.
namespace DocumentCore {

// A file in an archive as it's stored, for copying it to another without
// unpacking it.
struct ZipRaw {
  uint16_t Method = 0;
  uint32_t Crc = 0, Size = 0;
  std::string Packed;
};

class Zip {
public:
  Zip() = default;
  ~Zip();
  Zip(const Zip &) = delete;
  Zip &operator=(const Zip &) = delete;

  // False if path isn't a zip archive this can read. The file stays open,
  // and only what's asked for is read from it: an e-book full of pictures
  // isn't kept in memory. (Replaced on disk meanwhile, by a rename, this
  // still reads the one that was opened.)
  bool Open(const std::filesystem::path &path);
  // Names are found whatever their capitals if there's none spelled so, as
  // Office finds them.
  bool Has(const std::string &name) const { return Find(name) != nullptr; }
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
  const Entry *Find(const std::string &name) const;
  bool DataAt(const Entry &e, uint64_t &data) const;
  // length bytes from offset; false if the file is shorter.
  bool ReadAt(uint64_t offset, size_t length, std::string &out) const;
  void Close();
  int m_File = -1;
  uint64_t m_Size = 0;
  std::map<std::string, Entry> m_Entries;
  std::map<std::string, std::string> m_Folded; // Names by their small letters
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

} // namespace DocumentCore
