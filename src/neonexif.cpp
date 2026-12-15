#include "neonexif/neonexif.hpp"
#include "neonexif/reader.hpp"
#include "neonexif/tiff.hpp"
#include "neonexif/levenshtein.hpp"
#include "sub_ifds.hpp"

#include <cstring>
#include <cassert>
#include <optional>
#include <cmath>
#include <string_view>

namespace nexif {

bool debug_print_enabled = false;

/**
 * Taken from https://stackoverflow.com/a/42197629/155137
 * Translated by ChatGPT here:
 * https://chatgpt.com/c/68bef95a-32fc-8320-825d-86f3e99ff95c
 */
rational64s double_to_rational64s(double value, double accuracy)
{
  if (accuracy <= 0.0 || accuracy >= 1.0)
    throw std::out_of_range("accuracy must be > 0 and < 1");

  int sign = (value > 0) - (value < 0);
  if (sign < 0)
    value = -value;

  double maxError = (sign == 0) ? accuracy : value * accuracy;
  uint32_t n = static_cast<uint32_t>(std::floor(value));
  value -= n;

  if (value < maxError)
    return {static_cast<int32_t>(sign * (int)n), 1};

  if (1 - maxError < value)
    return {static_cast<int32_t>(sign * (int)(n + 1)), 1};

  double z = value;
  int32_t prevDen = 0, den = 1, num = 0;

  do {
    z = 1.0 / (z - std::floor(z));
    uint32_t temp = den;
    den = den * static_cast<uint32_t>(std::floor(z)) + prevDen;
    prevDen = temp;
    num = static_cast<uint32_t>(std::round(value * den));
  } while (std::fabs(value - double(num) / den) > maxError && z != std::floor(z));

  return {static_cast<int32_t>((n * den + num) * sign), den};
}

rational64u double_to_rational64u(double value, double accuracy)
{
  const rational64s r = double_to_rational64s(value, accuracy);
  return {uint32_t(r.num), uint32_t(r.denom)};
}

namespace {

bool guess_file_type(Reader &reader)
{
  using namespace std::string_view_literals;
  const char *data = reader.data;

  const std::string_view fujifilm_magic = "FUJIFILMCCD-RAW"sv;
  if (std::memcmp(data, fujifilm_magic.data(), fujifilm_magic.length()) == 0) {
    reader.file_type = FUJIFILM_RAF;
    reader.file_type_variant = STANDARD;
    return true;
  }

  const std::string_view mrw_magic = "\0MRM"sv;
  if (std::memcmp(data, mrw_magic.data(), mrw_magic.length()) == 0) {
    reader.file_type = MRW;
    reader.file_type_variant = STANDARD;
    return true;
  }

  const std::string_view fovb_magic = "FOVb"sv;
  if (std::memcmp(data, fovb_magic.data(), fovb_magic.length()) == 0) {
    reader.file_type = SIGMA_FOVB;
    reader.file_type_variant = STANDARD;
    return true;
  }

  const int ciff_magic_offset = 6;
  const std::string_view ciff_magic = "HEAPCCDR"sv;
  if (std::memcmp(data + ciff_magic_offset, ciff_magic.data(), ciff_magic.length()) == 0) {
    reader.file_type = CIFF;
    reader.file_type_variant = STANDARD;
    DEBUG_PRINT("Detected CIFF (CRW)");
    return true;
  }

  // ISO base media: a box size, "ftyp", then the major brand. Canon's CR3
  // is brand "crx ".
  const std::string_view cr3_magic = "ftypcrx "sv;
  if (reader.file_length >= 12 && std::memcmp(data + 4, cr3_magic.data(), cr3_magic.length()) == 0) {
    reader.file_type = CANON_CR3;
    reader.file_type_variant = STANDARD;
    reader.byte_order = std::endian::big;
    DEBUG_PRINT("Detected CR3");
    return true;
  }

  if (data[0] == char(0xff) && data[1] == char(0xd8) && data[2] == char(0xff)) {
    // JPEG SOI marker + first byte of next marker.
    reader.file_type = JPEG;
    reader.file_type_variant = STANDARD;
    reader.byte_order = std::endian::big;
    return true;
  } else if ((data[0] == 'I' && data[1] == 'I') || (data[0] == 'M' && data[1] == 'M')) {
    if (data[0] == 'I') {
      reader.byte_order = std::endian::little;
      DEBUG_PRINT("Byte order Intel");
    } else {
      reader.byte_order = std::endian::big;
      DEBUG_PRINT("Byte order Minolta");
    }
    if (reader.skip(2)) {
      return false;
    }
    uint16_t magic = reader.read<uint16_t>();

    if (magic == 42) {
      reader.file_type = TIFF;
      reader.file_type_variant = STANDARD;
      DEBUG_PRINT("Detected TIFF");
      return true;
    } else if (magic == 0x4f52 || magic == 0x5352) {
      reader.file_type = TIFF;
      reader.file_type_variant = TIFF_ORF;
      DEBUG_PRINT("Detected TIFF/ORF");
      return true;
    } else if (magic == 0x55) {
      reader.file_type = TIFF;
      reader.file_type_variant = TIFF_RW2;
      DEBUG_PRINT("Detected TIFF/RW2");
      return true;
    }
  }

  return false;
}


/// One ISO base media box: where its payload starts and how long it is.
struct Box {
  size_t payload;
  size_t length;
};

inline uint32_t load_u32_be(const char *p)
{
  const uint8_t *b = (const uint8_t *)p;
  return (uint32_t(b[0]) << 24) | (uint32_t(b[1]) << 16) | (uint32_t(b[2]) << 8) | uint32_t(b[3]);
}

/// The first box of the given type ("moov": its four characters as the file
/// has them) among the boxes in [begin, end).
std::optional<Box> find_box(const char *data, size_t begin, size_t end, const char (&type)[5])
{
  size_t pos = begin;
  while (pos + 8 <= end) {
    uint64_t size = load_u32_be(data + pos);
    const bool match = std::memcmp(data + pos + 4, type, 4) == 0;
    size_t header = 8;
    if (size == 1) {  // 64-bit size follows the type
      if (pos + 16 > end) {
        return std::nullopt;
      }
      size = (uint64_t(load_u32_be(data + pos + 8)) << 32) | load_u32_be(data + pos + 12);
      header = 16;
    } else if (size == 0) {  // up to the end of the enclosing box
      size = end - pos;
    }
    if (size < header || size > end - pos) {
      return std::nullopt;
    }
    if (match) {
      return Box{pos + header, size_t(size) - header};
    }
    pos += size;
  }
  return std::nullopt;
}

/// The first sample of the CR3's timed metadata track (the trak whose sample
/// description is 'CTMD'): moov > trak > mdia > minf > stbl, with the sample's
/// size in stsz and its offset in co64 (or stco).
std::optional<Box> find_ctmd_sample(const char *data, size_t file_length, Box moov)
{
  for (size_t pos = moov.payload; pos < moov.payload + moov.length;) {
    std::optional<Box> trak = find_box(data, pos, moov.payload + moov.length, "trak");
    if (!trak) {
      return std::nullopt;
    }
    pos = trak->payload + trak->length;
    std::optional<Box> mdia = find_box(data, trak->payload, trak->payload + trak->length, "mdia");
    std::optional<Box> minf = mdia ? find_box(data, mdia->payload, mdia->payload + mdia->length, "minf") : std::nullopt;
    std::optional<Box> stbl = minf ? find_box(data, minf->payload, minf->payload + minf->length, "stbl") : std::nullopt;
    if (!stbl) {
      continue;
    }
    const size_t sbegin = stbl->payload, send = stbl->payload + stbl->length;
    // stsd, stsz, stco and co64 are full boxes: 4 bytes of version and flags first.
    std::optional<Box> stsd = find_box(data, sbegin, send, "stsd");
    if (!stsd || stsd->length < 8 || !find_box(data, stsd->payload + 8, stsd->payload + stsd->length, "CTMD")) {
      continue;
    }
    std::optional<Box> stsz = find_box(data, sbegin, send, "stsz");
    if (!stsz || stsz->length < 12) {
      return std::nullopt;
    }
    uint32_t size = load_u32_be(data + stsz->payload + 4);  // 0: sizes per sample follow the count
    if (size == 0) {
      if (stsz->length < 16 || load_u32_be(data + stsz->payload + 8) == 0) {
        return std::nullopt;
      }
      size = load_u32_be(data + stsz->payload + 12);
    }
    uint64_t offset;
    if (std::optional<Box> co64 = find_box(data, sbegin, send, "co64"); co64 && co64->length >= 16) {
      offset = uint64_t(load_u32_be(data + co64->payload + 8)) << 32 | load_u32_be(data + co64->payload + 12);
    } else if (std::optional<Box> stco = find_box(data, sbegin, send, "stco"); stco && stco->length >= 12) {
      offset = load_u32_be(data + stco->payload + 8);
    } else {
      return std::nullopt;
    }
    if (offset > file_length || size > file_length - offset) {
      return std::nullopt;
    }
    return Box{size_t(offset), size};
  }
  return std::nullopt;
}

/// A TIFF structure embedded in a CR3 CMT box: its byte order and root IFD
/// offset, relative to the box's payload.
std::optional<ParseError> open_embedded_tiff(Reader &tr, uint32_t *root_ifd)
{
  if (tr.file_length < 8) {
    return PARSE_ERROR(CORRUPT_DATA, "CR3 TIFF box too small", nullptr);
  }
  if (tr.data[0] == 'I' && tr.data[1] == 'I') {
    tr.byte_order = std::endian::little;
  } else if (tr.data[0] == 'M' && tr.data[1] == 'M') {
    tr.byte_order = std::endian::big;
  } else {
    return PARSE_ERROR(CORRUPT_DATA, "CR3 TIFF box", "II or MM header not found");
  }
  RETURN_IF_OPT_ERROR(tr.seek(4));
  *root_ifd = tr.read_u32();
  return std::nullopt;
}

}  // namespace

std::optional<ParseError> read_exif(
  Reader &r,
  ExifData &data,
  FileType *ft,
  FileTypeVariant *ftv
);

std::optional<ParseError> find_and_parse_tiff_style_exif_segment(Reader &r, ExifData &data)
{
  DEBUG_PRINT("Searching for Exif00 marker");
  // Hard to parse for now.
  using namespace std::string_view_literals;
  std::string_view file_view{r.data, r.file_length};
  std::string_view exif_header = "Exif\0\0"sv;
  size_t offset = 0;
  while (offset != std::string_view::npos) {
    offset = file_view.find(exif_header, offset);
    if (offset == std::string_view::npos) {
      break;
    }
    std::string_view exif_header_mm = "Exif\0\0MM"sv;
    std::string_view exif_header_ii = "Exif\0\0II"sv;
    if (file_view.substr(offset, 8) == exif_header_ii) {
      break;
    } else if (file_view.substr(offset, 8) == exif_header_mm) {
      break;
    }
  }
  if (offset == std::string_view::npos) {
    return ParseError{ParseError::UNKNOWN_FILE_TYPE, "Cannot find Exif marker.", nullptr};
  }

  DEBUG_PRINT("Found Exif00 marker at offset %zu", offset);
  Reader tiff_reader{r.warnings};
  tiff_reader.data = r.data + offset + 6;
  tiff_reader.file_length = r.file_length - offset - 6;
  if (auto error = read_exif(tiff_reader, data, nullptr, nullptr)) {
    return error.value();
  } else {
    return std::nullopt;
  }
}

std::optional<ParseError> read_exif(
  Reader &r,
  ExifData &data,
  FileType *ft,
  FileTypeVariant *ftv
)
{
  DEBUG_PRINT("Input size: %zu\n", r.file_length);
  r.exif_data = &data;
  if (!guess_file_type(r)) {
    return PARSE_ERROR(UNKNOWN_FILE_TYPE, "Cannot determine file type.", nullptr);
  }
  if (ft)
    *ft = r.file_type;
  if (ftv)
    *ftv = r.file_type_variant;
  data.file_type = r.file_type;
  data.file_type_variant = r.file_type_variant;
  switch (data.file_type) {
    case TIFF: {
      if (auto error = tiff::read_tiff(r, data)) {
        return error.value();
      }
      return std::nullopt;
    }
    case JPEG: {
      uint32_t segment_offset = 0;
      while (segment_offset < r.file_length) {
        RETURN_IF_OPT_ERROR(r.seek(segment_offset));
        int marker = r.read_u16();
        DEBUG_PRINT("JPEG marker: %x", marker);
        if (marker == 0xFFD9 /* EOF */) {
          break;
        } else if (marker == 0xFFD8 /* SOI */) {
          segment_offset = 2;
        } else if (marker == 0xFFDA /* SOS */) {
          // The start-of-scan segment length is only the header.
          // It lies to us about the actual size of the segment.
          // So let's stop reading here, assuming there are no
          // useful segments behind this point in the JPEG file.
          break;
        } else {
          uint16_t length = r.read_u16();
          if (marker == 0xFFE1 /* APP1 */) {
            Reader tiff_reader{r.warnings};
            tiff_reader.data = r.data + 12;
            tiff_reader.file_length = length - sizeof(uint16_t);
            if (auto error = read_exif(tiff_reader, data, nullptr, nullptr)) {
              return error.value();
            } else {
              return std::nullopt;
            }
          }
          segment_offset += length + sizeof(uint16_t);  // Length includes the length field.
        }
      }
      return PARSE_ERROR(CORRUPT_DATA, "APP1 marker not found", nullptr);
    }
    case FUJIFILM_RAF: {
      r.byte_order = std::endian::big;
      RETURN_IF_OPT_ERROR(r.seek(0x54));
      int offset = r.read_u32() + 12;
      int length = r.read_u32();
      DEBUG_PRINT("Fujifilm IFD0 offset: %x len=%x\n", offset, length);

      Reader tiff_reader{r.warnings};
      tiff_reader.data = r.data + offset;
      tiff_reader.file_length = r.file_length - offset;
      if (auto error = read_exif(tiff_reader, data, nullptr, nullptr)) {
        return error.value();
      } else {
        return std::nullopt;
      }
    }
    case MRW: {
      r.byte_order = std::endian::big;
      RETURN_IF_OPT_ERROR(r.seek(4));
      int header_len = r.read_u32();
      bool tiff_found = false;
      while (header_len > 0) {
        uint32_t pos = r.ptr;
        uint32_t tag = r.read_u32();
        uint32_t len = r.read_u32();
        DEBUG_PRINT("MRW tag=%x len=%x", tag, len);
        switch (tag) {
          case 0x505244:
            DEBUG_PRINT("MRW::PRD");
            break;
          case 0x545457:
            DEBUG_PRINT("MRW::TTW");

            Reader tiff_reader{r.warnings};
            tiff_reader.data = r.data + r.ptr;
            tiff_reader.file_length = len;
            if (auto error = read_exif(tiff_reader, data, nullptr, nullptr)) {
              return error.value();
            } else {
              tiff_found = true;
            }
        }
        header_len -= 8 + len;
        RETURN_IF_OPT_ERROR(r.seek(pos + len + 2 * sizeof(uint32_t)));
      }
      if (tiff_found) {
        return std::nullopt;
      }
    }
    case CANON_CR3: {
      // moov > uuid (Canon) > CMT1 (IFD0), CMT2 (EXIF IFD), CMT3 (Canon
      // MakerNote IFD), CMT4 (GPS IFD): each a TIFF structure of its own,
      // with offsets relative to its own header.
      static const uint8_t canon_uuid[16] = {
        0x85, 0xc0, 0xb6, 0x87, 0x82, 0x0f, 0x11, 0xe0, 0x81, 0x11, 0xf4, 0xce, 0x46, 0x2b, 0x6a, 0x48,
      };
      std::optional<Box> moov = find_box(r.data, 0, r.file_length, "moov");
      if (!moov) {
        return PARSE_ERROR(CORRUPT_DATA, "CR3 without moov box", nullptr);
      }
      std::optional<Box> canon;
      for (size_t pos = moov->payload; pos < moov->payload + moov->length;) {
        std::optional<Box> uuid = find_box(r.data, pos, moov->payload + moov->length, "uuid");
        if (!uuid) {
          break;
        }
        if (uuid->length >= 16 && std::memcmp(r.data + uuid->payload, canon_uuid, 16) == 0) {
          canon = uuid;
          break;
        }
        pos = uuid->payload + uuid->length;
      }
      if (!canon) {
        return PARSE_ERROR(CORRUPT_DATA, "CR3 without Canon metadata box", nullptr);
      }
      const size_t cbegin = canon->payload + 16, cend = canon->payload + canon->length;

      const auto embedded = [&](const char (&name)[5], Reader &tr) -> bool {
        std::optional<Box> b = find_box(r.data, cbegin, cend, name);
        if (!b) {
          return false;
        }
        tr.data = r.data + b->payload;
        tr.file_length = b->length;
        tr.exif_data = &data;
        return true;
      };

      // CMT1 first: the make it reads decides how the MakerNote is parsed.
      {
        Reader tr{r.warnings};
        if (!embedded("CMT1", tr)) {
          return PARSE_ERROR(CORRUPT_DATA, "CR3 without CMT1 box", nullptr);
        }
        RETURN_IF_OPT_ERROR(tiff::read_tiff(tr, data));
      }
      {
        Reader tr{r.warnings};
        if (embedded("CMT2", tr)) {
          uint32_t ifd;
          RETURN_IF_OPT_ERROR(open_embedded_tiff(tr, &ifd));
          if (auto error = tiff::parse_exif_ifd(tr, data, ifd, &ifd)) {
            r.warnings.emplace_back(error->message, error->what);
          }
        }
      }
      {
        Reader tr{r.warnings};
        if (embedded("CMT3", tr)) {
          uint32_t ifd;
          RETURN_IF_OPT_ERROR(open_embedded_tiff(tr, &ifd));
          RETURN_IF_OPT_ERROR(tr.seek(ifd));
          if (auto error = makernote::canon::parse_makernote(tr, data)) {
            r.warnings.emplace_back(error->message, error->what);
          }
        }
      }
      // The timed metadata: records of {u32 size, u16 type, 6 bytes, payload},
      // little-endian. Types 7 to 9 hold {u32 size, u32 tag, TIFF} records, of
      // which tag 0x927c is a MakerNote: on the R-series bodies, the only one
      // with the ColorData (white balances).
      if (std::optional<Box> ctmd = find_ctmd_sample(r.data, r.file_length, *moov)) {
        const char *c = r.data + ctmd->payload;
        const auto u32_le = [](const char *p) {
          const uint8_t *b = (const uint8_t *)p;
          return uint32_t(b[0]) | uint32_t(b[1]) << 8 | uint32_t(b[2]) << 16 | uint32_t(b[3]) << 24;
        };
        constexpr uint32_t record_header = 12, exif_info_header = 8, tag_makernote = 0x927c;
        for (size_t pos = 0; pos + record_header <= ctmd->length;) {
          uint32_t size = u32_le(c + pos);
          uint16_t type = uint16_t(uint8_t(c[pos + 4]) | uint8_t(c[pos + 5]) << 8);
          if (size < record_header || size > ctmd->length - pos) {
            break;
          }
          if (type >= 7 && type <= 9) {
            for (size_t q = pos + record_header; q + exif_info_header <= pos + size;) {
              uint32_t len = u32_le(c + q);
              if (len < exif_info_header || len > pos + size - q) {
                break;
              }
              if (u32_le(c + q + 4) == tag_makernote) {
                Reader tr{r.warnings};
                tr.data = c + q + exif_info_header;
                tr.file_length = len - exif_info_header;
                tr.exif_data = &data;
                uint32_t ifd;
                std::optional<ParseError> error = open_embedded_tiff(tr, &ifd);
                if (!error) {
                  error = tr.seek(ifd);
                }
                if (!error) {
                  error = makernote::canon::parse_timed_makernote(tr, data);
                }
                if (error) {
                  r.warnings.emplace_back(error->message, error->what);
                }
              }
              q += len;
            }
          }
          pos += size;
        }
      }
      // CMT4 holds GPS, which no other format parses either.
      return std::nullopt;
    }
    case SIGMA_FOVB: {
      return find_and_parse_tiff_style_exif_segment(r, data);
    }
    default: {
      // We don't know, let's just try to find it.
      auto err = find_and_parse_tiff_style_exif_segment(r, data);
      if (!err) {
        // It worked!
        return std::nullopt;
      }
    }
  }

  return PARSE_ERROR(UNKNOWN_FILE_TYPE, "Parser not implemented", to_str(data.file_type, data.file_type_variant));
}

ParseResult<ExifData> read_exif(
  std::string_view path,
  FileType *ft,
  FileTypeVariant *ftv
)
{
  size_t file_length;
  char *data = map_file(path, &file_length);
  ASSERT_OR_PARSE_ERROR(data != NULL, CANNOT_OPEN_FILE, "Cannot open file.", nullptr);
  ASSERT_OR_PARSE_ERROR(file_length > 100, CORRUPT_DATA, "File too small.", nullptr);

  ParseResult<ExifData> result = read_exif(data, file_length, ft, ftv);
  unmap_file(data, file_length);
  return result;
}

ParseResult<ExifData> read_exif(
  const char *buffer,
  size_t length,
  FileType *ft,
  FileTypeVariant *ftv
)
{
  ASSERT_OR_PARSE_ERROR(buffer != NULL, CANNOT_OPEN_FILE, "No buffer provided.", nullptr);
  ASSERT_OR_PARSE_ERROR(length > 100, CORRUPT_DATA, "Buffer too small.", nullptr);

  ParseResult<ExifData> result{ExifData{}};
  Reader r{result.warnings};
  r.data = buffer;
  r.file_length = length;
  if (auto error = read_exif(r, std::get<0>(result._v), ft, ftv)) {
    result._v = error.value();
  }
  return result;
}

std::vector<uint8_t> generate_exif_jpeg_binary_data(const ExifData &data)
{
  std::vector<uint8_t> result;
  result.reserve(1024 * 8);

  // APP1 marker
  result.push_back(0xff);
  result.push_back(0xe1);

  // Length placeholder!
  result.push_back(0);
  result.push_back(0);

  result.push_back('E');
  result.push_back('x');
  result.push_back('i');
  result.push_back('f');
  result.push_back(0);
  result.push_back(0);

  Writer w(result);
  w.tiff_base_offset = w.pos;
  size_t size = tiff::write_tiff(w, data);

  // Fill in the size in the placeholder
  size += 8;  // size + Exif00
  result[2] = (size & 0xff00) >> 8;
  result[3] = (size & 0x00ff);

  return result;
}

/**
 * This is a rather ugly function that tries to split of the maker name
 * in the model name of something while picking a common name for said
 * maker, instead of one of the many variations.
 *
 * Examples:
 *  - "NIKON COORPORATION D650" becomes "Nikon", "D650".
 *  - "Canon DX400", this function will return "Canon", "DX400".
 *
 * It does so by checking for a list of hardcoded prefixes; the makers.
 * It disgrards some small rebrandings that happened throughout history.
 * For example, "Carl Zeiss" gets normalized to the new "Zeiss". This
 * makes it slightly easier to look through a list of brand names.
 */
std::pair<std::string_view, std::string_view> normalize_maker_and_model(std::string_view maker, std::string_view model)
{
  using namespace std::string_view_literals;
  char lower_model[256];
  std::transform(model.begin(), std::min(model.begin() + sizeof(lower_model), model.end()), lower_model, ::tolower);
  std::string_view lm(lower_model, model.length());

  char lower_prefix[64];

  const auto test = [&](std::string_view prefix) {
    std::transform(prefix.begin(), prefix.end(), lower_prefix, ::tolower);
    lower_prefix[prefix.length()] = ' ';
    if (lm.starts_with(std::string_view(lower_prefix, prefix.length() + 1))) {
      maker = prefix;
      model = model.substr(prefix.length() + 1);
      return true;
    }
    return false;
  };

  if (false || test("Nikon"sv) || test("Canon"sv) || test("Samyang"sv) || test("Sigma"sv) || test("Olympus"sv) || test("Minolta"sv) || test("Samsung"sv) || test("Tamron"sv)) {
    // Stripped it!
  } else {
    if (lm.starts_with("carl zeiss "sv)) {
      model = model.substr("carl zeiss "sv.length());
      maker = "Zeiss"sv;
    } else if (lm.starts_with("voigtlander "sv)) {
      model = model.substr("Voigtländer "sv.length());
      maker = "Voigtländer"sv;
    } else if (lm.starts_with("meke "sv)) {
      model = model.substr("MEKE "sv.length());
      maker = "Meike"sv;
    } else if (maker.length() < 63) {
      test(maker);
    }
  }

  return {maker, model};
}

std::array<std::string_view, 8> resolve_lens_possibilities(const ExifData &data)
{
  std::array<std::string_view, 8> possible_lenses;

  auto &exif = data.exif;
  if (exif.lens_model.is_set && exif.possible_lenses.value.num == 0) {
    possible_lenses[0] = exif.lens_model.value.view();
    return possible_lenses;
  }
  if (exif.possible_lenses && exif.possible_lenses.value.num >= 1) {
    if (exif.possible_lenses.value.num == 1) {
      possible_lenses[0] = exif.possible_lenses.value.values[0];
      return possible_lenses;
    } else {
      // There are multiple options, let's see if the lens model actually tells us which
      // one.
      if (exif.lens_model) {
        auto [lmaker, lmodel] = normalize_maker_and_model(exif.lens_make.value.view(), exif.lens_model.value.view());
        LevenshteinCosts lsc{
          .deletion = 3,
          .insertion = 3,
          .capitalizaton = 1,
          .substitution = 2,
        };
        int best = 10000;
        int best_i = 0;
        for (int i = 0; i < exif.possible_lenses.value.num; ++i) {
          auto [cmaker, cmodel] = normalize_maker_and_model(
            {}, exif.possible_lenses.value.values[i]
          );
          int dist = levenshtein_distance(cmaker, lmaker, lsc) + levenshtein_distance(cmodel, lmodel, lsc);
          if (dist < best) {
            best_i = i;
            best = dist;
          }
        }
        if (best < 10) {
          possible_lenses[0] = exif.possible_lenses.value.values[best_i];
          return possible_lenses;
        }
      }
    }

    for (int i = 0; i < exif.possible_lenses.value.num; ++i) {
      possible_lenses[i] = exif.possible_lenses.value.values[i];
    }
  }
  return possible_lenses;
}

};  // namespace nexif
