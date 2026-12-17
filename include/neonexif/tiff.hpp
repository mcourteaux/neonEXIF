#pragma once

#include "neonexif/neonexif.hpp"
#include "neonexif/reader.hpp"

#include <cstring>
#include <cassert>
#include <optional>

namespace nexif {
namespace tiff {

constexpr static uint16_t IFD0 = 0x1;
constexpr static uint16_t IFD1 = 0x2;
constexpr static uint16_t IFD_EXIF = 0x4;
constexpr static uint16_t IFD_INTEROP = 0x8;
constexpr static uint16_t IFD_GPS = 0x10;
constexpr static uint16_t IFD_01 = 0x3;
constexpr static uint16_t IFD_ALL = 0xffff;

enum class DType : uint16_t {
  BYTE = 1,        // unsigned
  ASCII = 2,       // a single byte
  SHORT = 3,       // unsigned 16-bit
  LONG = 4,        // unsigned 32-bit
  RATIONAL = 5,    // two LONGs (num/denom)
  SBYTE = 6,       // signed byte 8-bit
  UNDEFINED = 7,   // one byte
  SSHORT = 8,      // signed 16-bit
  SLONG = 9,       // 32-bit signed
  SRATIONAL = 10,  // two SLONGs (num/denom).
  FLOAT = 11,      // 32-bit IEEE float
  DOUBLE = 12,     // 64-bit IEEE float
  IFD = 13,        // a LONG: the offset of a sub-IFD (TIFF-EP; Olympus MakerNotes)
};

inline const char *to_str(DType d)
{
  switch (d) {
    case DType::BYTE: return "BYTE";
    case DType::ASCII: return "ASCII";
    case DType::SHORT: return "SHORT";
    case DType::LONG: return "LONG";
    case DType::RATIONAL: return "RATIONAL";
    case DType::SBYTE: return "SBYTE";
    case DType::UNDEFINED: return "UNDEFINED";
    case DType::SSHORT: return "SSHORT";
    case DType::SLONG: return "SLONG";
    case DType::SRATIONAL: return "SRATIONAL";
    case DType::FLOAT: return "FLOAT";
    case DType::DOUBLE: return "DOUBLE";
    case DType::IFD: return "IFD";
  }
  return "Unknown";
}

inline int32_t size_of_dtype(DType dt)
{
  switch (dt) {
    case DType::BYTE:
    case DType::SBYTE:
    case DType::UNDEFINED:
    case DType::ASCII: return 1;
    case DType::SSHORT:
    case DType::SHORT: return 2;
    case DType::FLOAT:
    case DType::IFD:
    case DType::LONG:
    case DType::SLONG: return 4;
    case DType::DOUBLE:
    case DType::RATIONAL:
    case DType::SRATIONAL: return 8;
  };
  return 0;
}

template <typename T>
inline bool matches_dtype(DType dtype)
{
  if constexpr (std::is_same_v<T, char>) {
    return dtype == DType::UNDEFINED || dtype == DType::BYTE || dtype == DType::SBYTE;
  } else if constexpr (std::is_same_v<T, uint8_t>) {
    return dtype == DType::UNDEFINED || dtype == DType::BYTE;
  } else if constexpr (std::is_same_v<T, int8_t>) {
    return dtype == DType::UNDEFINED || dtype == DType::SBYTE;
  } else if constexpr (std::is_same_v<T, CharData>) {
    return dtype == DType::ASCII || dtype == DType::UNDEFINED;
  } else if constexpr (std::is_same_v<T, uint16_t>) {
    return dtype == DType::SHORT;
  } else if constexpr (std::is_same_v<T, int16_t>) {
    return dtype == DType::SSHORT;
  } else if constexpr (std::is_same_v<T, uint32_t>) {
    return dtype == DType::LONG;
  } else if constexpr (std::is_same_v<T, int32_t>) {
    return dtype == DType::SLONG;
  } else if constexpr (std::is_same_v<T, rational64u>) {
    return dtype == DType::RATIONAL;
  } else if constexpr (std::is_same_v<T, rational64s>) {
    return dtype == DType::SRATIONAL;
  } else if constexpr (std::is_same_v<T, float>) {
    return dtype == DType::FLOAT;
  } else if constexpr (std::is_same_v<T, double>) {
    return dtype == DType::DOUBLE;
  } else if constexpr (std::is_same_v<T, DateTime>) {
    return dtype == DType::ASCII;
  }
  return false;
}
template <typename T>
bool fits_dtype(DType dtype)
{
  if (dtype == DType::ASCII)
    return false;

  // clang-format off
  if constexpr (std::is_same_v<T, uint8_t> || std::is_same_v<T, int8_t>) {
    return dtype == DType::BYTE
        || dtype == DType::UNDEFINED
        || dtype == DType::SBYTE
        ;
  } else if constexpr (std::is_same_v<T, uint16_t> || std::is_same_v<T, int16_t>) {
    return dtype == DType::BYTE
        || dtype == DType::UNDEFINED
        || dtype == DType::SBYTE
        || dtype == DType::SHORT
        || dtype == DType::SSHORT
        ;
  } else if constexpr (std::is_same_v<T, uint32_t> || std::is_same_v<T, int32_t>) {
    return dtype == DType::BYTE
        || dtype == DType::UNDEFINED
        || dtype == DType::SBYTE
        || dtype == DType::SHORT
        || dtype == DType::SSHORT
        || dtype == DType::SLONG
        || dtype == DType::LONG
        ;
  } else if constexpr (std::is_same_v<T, float>) {
    return dtype == DType::FLOAT;
  } else if constexpr (std::is_same_v<T, double>) {
    return dtype == DType::FLOAT
        || dtype == DType::DOUBLE
        ;
  }
  // clang-format on
  return false;
}

struct ifd_entry {
  constexpr static int BINARY_SIZE = 2 + 2 + 4 + 4;
  uint16_t tag;
  DType type;
  uint32_t count;
  uint8_t data[4];

  uint32_t offset(Reader &r) const
  {
    return load<uint32_t>((const char *)data, r.byte_order);
  }

  int32_t size() const
  {
    return count * size_of_dtype(type);
  }

  ParseResult<std::string_view> data_view(Reader &r) const
  {
    int32_t s = size();
    if (s <= 4) {
      return std::string_view{(char *)&data[0], (size_t)s};
    } else {
      uint32_t o = offset(r);
      return r.data_view(o, s);
    }
  }
};
static_assert(sizeof(ifd_entry) == ifd_entry::BINARY_SIZE);

ifd_entry read_ifd_entry(Reader &r);

void debug_print_ifd_entry(Reader &r, const ifd_entry &e, const char *(*to_str)(uint16_t tag));
void debug_print_ifd_entry(Reader &r, const ifd_entry &e, const char *tag_name);

namespace {
template <typename T, bool is_enum = std::is_enum_v<T>>
struct base_type {
  using type = T;
};

template <typename T>
struct base_type<T, true> {
  using type = std::underlying_type_t<T>;
};
}  // namespace

/// Where `size` bytes at `offset` into the entry's value are: inline in the
/// entry when the value fits in four bytes, else in the data (null when out of it).
inline const char *entry_value_bytes(const ifd_entry &entry, uint32_t offset, uint32_t size, Reader &r)
{
  if (entry.size() <= 4) {
    return offset + size <= 4 ? (const char *)entry.data + offset : nullptr;
  }
  const uint64_t at = uint64_t(entry.offset(r)) + offset;
  return r.in_bounds(at, size) ? r.data + at : nullptr;
}

/// A T at byte `offset` into the entry's value, whatever the entry's type.
template <typename T>
ParseResult<T> fetch_entry_value_raw_offset(const ifd_entry &entry, int offset, Reader &r)
{
  ASSERT_OR_PARSE_ERROR(offset < entry.size(), CORRUPT_DATA, "entry offset out of bounds", nullptr);
  const char *p = entry_value_bytes(entry, offset, sizeof(T), r);
  ASSERT_OR_PARSE_ERROR(p, CORRUPT_DATA, "data offset out of bounds", nullptr);
  return load<T>(p, r.byte_order);
}

/// Value `idx` of the entry, as a T: a narrower type of the entry (a SHORT for
/// a uint32_t) is widened, without sign extension.
template <typename T>
ParseResult<T> fetch_entry_value(const ifd_entry &entry, int idx, Reader &r)
{
  ASSERT_OR_PARSE_ERROR(idx < entry.count, CORRUPT_DATA, "entry index out of bounds", nullptr);
  const int32_t elem_size = size_of_dtype(entry.type);
  assert(sizeof(T) >= elem_size);
  if (elem_size == 0) {
    return T{};  // An unknown type.
  }
  const char *p = entry_value_bytes(entry, elem_size * idx, elem_size, r);
  ASSERT_OR_PARSE_ERROR(p, CORRUPT_DATA, "data offset out of bounds", nullptr);
  if constexpr (std::is_same_v<T, rational64u> || std::is_same_v<T, rational64s>) {
    return load<T>(p, r.byte_order);
  } else if constexpr (std::is_floating_point_v<T>) {
    return elem_size == 4 ? T(load<float>(p, r.byte_order)) : T(load<double>(p, r.byte_order));
  } else {
    switch (elem_size) {
      case 1: return T(load<uint8_t>(p, r.byte_order));
      case 2: return T(load<uint16_t>(p, r.byte_order));
      case 4: return T(load<uint32_t>(p, r.byte_order));
      default: return T(load<uint64_t>(p, r.byte_order));
    }
  }
}

template <typename TagInfo>
inline ParseResult<bool> parse_tag(Reader &r, Tag<typename TagInfo::cpp_type> &tag, const ifd_entry &entry)
{
  using BType = base_type<typename TagInfo::scalar_cpp_type>::type;
  const char *tag_str = TagInfo::name;
  constexpr uint16_t tag_idval = TagInfo::TagId;
  if (entry.tag == tag_idval) {
    bool matches = matches_dtype<BType>(entry.type);
    bool fits = fits_dtype<BType>(entry.type);
    if (matches || fits) {
      if (TagInfo::count_spec::exif_count > 0 && entry.count != TagInfo::count_spec::exif_count && !TagInfo::count_spec::exif_var) {
        LOG_WARNING(r, "Warning: unexpected count for:", tag_str);
      }
      if (!matches) {
        LOG_WARNING(r, "Warning: dtype did not match, but fits.", tag_str);
      }
      if constexpr (std::is_same_v<BType, CharData>) {
        ASSERT_OR_PARSE_ERROR(
          r.exif_data->string_data_ptr + entry.count < sizeof(r.exif_data->string_data),
          INTERNAL_ERROR, "Internal error: no enough string space.", tag_str
        );
        int cnt = entry.count;
        DECL_OR_RETURN(std::string_view, sv, entry.data_view(r));
        if (entry.type == DType::ASCII) {
          cnt = 0;
          while (cnt < entry.count && sv[cnt] != 0) {
            cnt++;
          }
          sv = sv.substr(0, cnt);
        }
        if (cnt == 0) {
          tag.is_set = false;
          return true;
        }
        tag.value = r.exif_data->store_string_data(sv);
        if (entry.type == DType::ASCII) {
          DEBUG_PRINT("store string data of length %d: %.*s", cnt, cnt, tag.value.data());
        } else {
          DEBUG_PRINT("store byte-data of length %d", cnt);
        }
        DEBUG_PRINT("CharData %p: %+d  (len %u)", (void *)&tag.value, tag.value.ptr_offset, tag.value.length);
        tag.parsed_from = tag_idval;
        tag.is_set = true;
        return true;
      } else if constexpr (std::is_same_v<BType, rational64s> || std::is_same_v<BType, rational64u>) {
        int mark = r.ptr;
        RETURN_IF_OPT_ERROR(r.seek(entry.offset(r)));
        tag.value = {};
        if constexpr (TagInfo::count_spec::exif_count == 1) {
          tag.value.num = r.read_u32();
          tag.value.denom = r.read_u32();
        } else {
          for (int i = 0; i < entry.count; ++i) {
            typename TagInfo::scalar_cpp_type val;
            val.num = r.read_u32();
            val.denom = r.read_u32();
            if constexpr (TagInfo::count_spec::exif_var) {
              tag.value.push_back(val);
            } else {
              tag.value[i] = val;
            }
          }
        }
        tag.parsed_from = tag_idval;
        tag.is_set = true;
        RETURN_IF_OPT_ERROR(r.seek(mark));
        return true;
      } else if constexpr (std::is_same_v<BType, DateTime>) {
        DECL_OR_RETURN(std::string_view, str, r.data_view(entry.offset(r), entry.count));
        DECL_OR_RETURN(DateTime, dt, parse_date_time(str));
        tag.value.year = dt.year, tag.value.month = dt.month, tag.value.day = dt.day;
        tag.value.hour = dt.hour, tag.value.minute = dt.minute, tag.value.second = dt.second;
        tag.is_set = true;
        tag.parsed_from = tag_idval;
        return true;
      } else {
        if constexpr (TagInfo::count_spec::exif_count == 1) {
          DECL_OR_RETURN(BType, value, fetch_entry_value<BType>(entry, 0, r));
          tag.value = (typename TagInfo::cpp_type)value;
        } else {
          int count = entry.count;
          if (count > TagInfo::count_spec::cpp_count) {
            count = TagInfo::count_spec::cpp_count;
            LOG_WARNING(r, "Truncated count", tag_str);
          }
          tag.value = {};
          for (int i = 0; i < count; ++i) {
            DECL_OR_RETURN(BType, val, fetch_entry_value<BType>(entry, i, r));
            if constexpr (TagInfo::count_spec::exif_var) {
              tag.value.push_back(val);
            } else {
              tag.value[i] = val;
            }
          }
        }
        tag.parsed_from = tag_idval;
        tag.is_set = true;
        return true;
      }
      // TODO count > 1 not yet implemented
      return PARSE_ERROR(UNKNOWN_FILE_TYPE, "tag dtype parser not implemented", tag_str);
    } else {
      LOG_WARNING(r, "Dtype in tag is incorrect", tag_str);
      return true;
      // return PARSE_ERROR(CORRUPT_DATA, "dtype in tag is incorrect", tag_str);
    }
  }
  return false;
}

#define NEXIF_PARSE_TAG(_struct, _name, _entry, _ifd_bits)       \
  {                                                              \
    using tag_info = TagInfo<(uint16_t)TagId::_name, _ifd_bits>; \
    assert(&(_struct) != nullptr);                               \
    auto tag_result = parse_tag<tag_info>(                       \
      r, _struct._name, _entry                                   \
    );                                                           \
    if (!tag_result)                                             \
      return tag_result.error();                                 \
    else if (tag_result.value())                                 \
      continue;                                                  \
  }

#define NEXIF_PARSE_TAG_CUSTOM(_name, _ifd_bits, _parse_lambda)          \
  {                                                                      \
    using tag_info = TagInfo<(uint16_t)TagId::_name, _ifd_bits>;         \
    if (tag_info::TagId == entry.tag) {                                  \
      if (auto err = [&]()->std::optional<ParseError> _parse_lambda()) { \
        return err;                                                      \
      }                                                                  \
      continue;                                                          \
    }                                                                    \
  }

std::optional<ParseError> read_tiff(
  Reader &r,
  ExifData &data
);

size_t write_tiff(Writer &w, const ExifData &data);

}  // namespace tiff
}  // namespace nexif
