#pragma once

#include "neonexif.hpp"
#include "mappedfile.hpp"

#include <cstring>
#include <cassert>
#include <optional>
#include <bit>

namespace nexif {

namespace {

#define PARSE_ERROR(code, msg, what)      \
  ParseError                              \
  {                                       \
    ParseError::Code::code, (msg), (what) \
  }
#define ASSERT_OR_PARSE_ERROR(cond, code, msg, what) \
  if (!(cond)) {                                     \
    return PARSE_ERROR(code, (msg), (what));         \
  }
#define RETURN_IF_OPT_ERROR(_call) \
  if (auto err = _call)            \
  return err.value()

#define LOG_WARNING(reader, msg, what)                      \
  do {                                                      \
    reader.warnings.push_back(ParseWarning((msg), (what))); \
    DEBUG_PRINT("Warning: %s (what: %s)", (msg), (what));   \
  } while (false)

}  // namespace

#define RELAXED_ASSERT_PARSE_ERROR_OR_WARNING(cond, r, code, msg, what) \
  if (!(cond)) {                                                        \
    if (r.strict_mode) {                                                \
      return PARSE_ERROR(code, (msg), (what));                          \
    } else {                                                            \
      r.warnings.emplace_back(msg, what);                               \
    }                                                                   \
  }

/// The value at `p`, at any alignment, stored in byte order `order`.
template <typename T>
inline T load(const char *p, std::endian order)
{
  if constexpr (std::is_same_v<T, rational64u> || std::is_same_v<T, rational64s>) {
    using N = decltype(T::num);
    return T{load<N>(p, order), load<N>(p + sizeof(N), order)};
  } else {
    T t;
    std::memcpy(&t, p, sizeof(T));  // Unaligned: compiles to a plain load.
    return order == std::endian::native ? t : nexif::byteswap(t);
  }
}

/// Stores `t` at `p`, at any alignment, in byte order `order`.
template <typename T>
inline void store(char *p, T t, std::endian order)
{
  if (order != std::endian::native) {
    t = nexif::byteswap(t);
  }
  std::memcpy(p, &t, sizeof(T));
}

/// The byte order of the TIFF structure starting at `p` ("II" or "MM"); none when there is none.
inline std::optional<std::endian> tiff_byte_order(const char *p)
{
  if (p[0] == 'I' && p[1] == 'I') {
    return std::endian::little;
  } else if (p[0] == 'M' && p[1] == 'M') {
    return std::endian::big;
  }
  return std::nullopt;
}

struct Reader {
  std::list<ParseWarning> &warnings;
  Reader(std::list<ParseWarning> &warnings) :
    warnings(warnings) {}

  /// A reader over `length` bytes at `data` (a block embedded in, or decrypted
  /// from, what `parent` reads) in byte order `order`, with `parent`'s warnings
  /// and settings.
  Reader(const Reader &parent, const char *data, size_t length, std::endian order) :
    warnings(parent.warnings),
    data(data),
    file_length(length),
    byte_order(order),
    strict_mode(parent.strict_mode),
    file_type(parent.file_type),
    file_type_variant(parent.file_type_variant),
    exif_data(parent.exif_data)
  {
  }

  const char *data{nullptr};
  size_t file_length{0};
  std::endian byte_order;
  bool strict_mode{false};

  FileType file_type;
  FileTypeVariant file_type_variant;

  ~Reader()
  {
  }

  Reader(Reader &&) = delete;
  Reader(const Reader &) = delete;
  Reader &operator=(const Reader &) = delete;
  Reader &operator=(Reader &&) = delete;

  int ptr{0};

  [[nodiscard]] inline std::optional<ParseError> seek(int offset)
  {
    ASSERT_OR_PARSE_ERROR(offset < (int)file_length, CORRUPT_DATA, "Seek out of bounds", nullptr);
    ptr = offset;
    return std::nullopt;
  }
  [[nodiscard]] inline std::optional<ParseError> skip(int num)
  {
    ASSERT_OR_PARSE_ERROR(ptr + num < (int)file_length, CORRUPT_DATA, "Skip out of bounds", nullptr);
    ptr += num;
    return std::nullopt;
  }

  inline ParseResult<std::string_view> data_view(uint32_t offset, uint32_t size)
  {
    ASSERT_OR_PARSE_ERROR(offset + size <= file_length, CORRUPT_DATA, "Data view out of bounds", nullptr);
    return std::string_view{data + offset, size};
  }

  /// The block [offset, offset + length) of the data, in byte order `order`:
  /// check its range with in_bounds() first.
  Reader sub(size_t offset, size_t length, std::endian order) const
  {
    return Reader(*this, data + offset, length, order);
  }

  /// Whether [offset, offset + size) lies within the data.
  bool in_bounds(uint64_t offset, uint64_t size) const
  {
    return offset + size <= file_length;
  }

  /// The value at `offset`, in the reader's byte order. Unchecked: check the
  /// range with in_bounds() first (once for a whole structure).
  template <typename T>
  inline T at(uint64_t offset) const
  {
    return load<T>(data + offset, byte_order);
  }

  template <typename T>
  inline T read()
  {
    T t = load<T>(data + ptr, byte_order);
    ptr += sizeof(T);
    return t;
  }

  inline void read_4bytes(uint8_t *dst)
  {
    std::memcpy(dst, &data[ptr], 4);
    ptr += 4;
  }

  // clang-format off
  inline uint8_t  read_u8()  { return read<uint8_t>();  }
  inline int8_t   read_s8()  { return read<int8_t>();   }
  inline uint16_t read_u16() { return read<uint16_t>(); }
  inline int16_t  read_s16() { return read<int16_t>();  }
  inline uint32_t read_u32() { return read<uint32_t>(); }
  inline int32_t  read_s32() { return read<int32_t>();  }
  inline uint64_t read_u64() { return read<uint64_t>(); }
  inline int64_t  read_s64() { return read<int64_t>();  }
  // clang-format on

  ExifData *exif_data{nullptr};

  struct SubIFDRef {
    uint32_t offset;
    uint32_t length;
    enum Type {
      EXIF,
      GPS,
      INTEROP,
      MAKERNOTE,
      SONY_SR2,
      OTHER
    } type;
    bool parsed{false};
  };
  vla<SubIFDRef, 16> subifd_refs;
};

struct Writer {
  std::vector<uint8_t> &dst;
  size_t pos{0};
  int32_t tiff_base_offset{0};

  Writer(std::vector<uint8_t> &dst) :
    dst(dst),
    pos(dst.size())
  {
  }

  int32_t current_in_tiff_pos() const
  {
    return pos - tiff_base_offset;
  }

  template <typename T>
  inline size_t write(const T &t)
  {
    size_t old_pos = pos;
    dst.insert(dst.begin() + old_pos, sizeof(T), 0);
    std::memcpy(&dst[old_pos], &t, sizeof(T));
    pos += sizeof(T);
    return old_pos;
  }

  template <typename T>
  inline void overwrite(size_t pos, const T &t)
  {
    assert(pos + sizeof(T) <= dst.size());
    std::memcpy(&dst[pos], &t, sizeof(T));
  }

  template <typename T>
  inline T read(size_t pos)
  {
    assert(pos + sizeof(T) <= dst.size());
    T t;
    std::memcpy(&t, &dst[pos], sizeof(T));
    return t;
  }

  inline size_t write_string(const char *str, uint32_t len)
  {
    size_t old_pos = pos;
    DEBUG_PRINT("Storing string at %zu data %u: %s", pos, len, str);
    dst.insert(dst.begin() + old_pos, str, str + len);
    pos += len;
    return old_pos;
  }

  inline size_t write_all(const std::vector<uint8_t> &buf)
  {
    size_t old_pos = pos;
    dst.insert(dst.begin() + pos, buf.begin(), buf.end());
    pos += buf.size();
    return old_pos;
  }

  // clang-format off
  inline size_t write_u8 (uint8_t v)  { return write(v); }
  inline size_t write_s8 (int8_t v)   { return write(v); }
  inline size_t write_u16(uint16_t v) { return write(v); }
  inline size_t write_s16(int16_t v)  { return write(v); }
  inline size_t write_u32(uint32_t v) { return write(v); }
  inline size_t write_s32(int32_t v)  { return write(v); }
  inline size_t write_u64(uint64_t v) { return write(v); }
  inline size_t write_s64(int64_t v)  { return write(v); }

  inline void overwrite_u8 (size_t p, uint8_t v)  { overwrite(p, v); }
  inline void overwrite_s8 (size_t p, int8_t v)   { overwrite(p, v); }
  inline void overwrite_u16(size_t p, uint16_t v) { overwrite(p, v); }
  inline void overwrite_s16(size_t p, int16_t v)  { overwrite(p, v); }
  inline void overwrite_u32(size_t p, uint32_t v) { overwrite(p, v); }
  inline void overwrite_s32(size_t p, int32_t v)  { overwrite(p, v); }
  inline void overwrite_u64(size_t p, uint64_t v) { overwrite(p, v); }
  inline void overwrite_s64(size_t p, int64_t v)  { overwrite(p, v); }

  inline uint8_t  read_u8 (size_t p) { return read<uint8_t> (p);  }
  inline int8_t   read_s8 (size_t p) { return read<int8_t>  (p);   }
  inline uint16_t read_u16(size_t p) { return read<uint16_t>(p); }
  inline int16_t  read_s16(size_t p) { return read<int16_t> (p);  }
  inline uint32_t read_u32(size_t p) { return read<uint32_t>(p); }
  inline int32_t  read_s32(size_t p) { return read<int32_t> (p);  }
  inline uint64_t read_u64(size_t p) { return read<uint64_t>(p); }
  inline int64_t  read_s64(size_t p) { return read<int64_t> (p);  }
  // clang-format on
};

}  // namespace nexif
