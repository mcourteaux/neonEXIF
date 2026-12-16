#include "neonexif/neonexif.hpp"
#include "neonexif/tiff.hpp"
#include "neonexif/tag_helpers.hpp"
#include "sub_ifds.hpp"

#include <algorithm>
#include <cmath>
#include <memory>

// Sony writes its private data in an SR2 block: DNGPrivateData (0xc634) in IFD0
// points to the SR2Private IFD, which gives the offset, length and key of the
// SR2SubIFD. That one is XOR'ed with a pad generated from the key; decrypted, it
// is a plain IFD whose offsets are absolute in the file.

// clang-format off

constexpr static uint16_t IFD_SONY_SR2 = 0x80;

#define NEXIF_ALL_SONY_SR2_TAGS(x)                                                                    \
x(0x7200, IFD_SONY_SR2, LONG     , uint32_t   , sr2_sub_ifd_offset         , count_var       )         \
x(0x7201, IFD_SONY_SR2, LONG     , uint32_t   , sr2_sub_ifd_length         , count_scalar    )         \
x(0x7221, IFD_SONY_SR2, UNDEFINED, uint8_t    , sr2_sub_ifd_key            , count_fixed<4>  )         \
x(0x7300, IFD_SONY_SR2, SHORT    , uint16_t   , black_level_rgbg           , count_fixed<4>  )         \
x(0x7302, IFD_SONY_SR2, SSHORT   , int16_t    , wb_grbg_levels_auto        , count_fixed<4>  )         \
x(0x7303, IFD_SONY_SR2, SSHORT   , int16_t    , wb_grbg_levels             , count_fixed<4>  )         \
x(0x7310, IFD_SONY_SR2, SHORT    , uint16_t   , black_level                , count_fixed<4>  )         \
x(0x7312, IFD_SONY_SR2, SSHORT   , int16_t    , wb_levels_auto             , count_fixed<4>  )         \
x(0x7313, IFD_SONY_SR2, SSHORT   , int16_t    , wb_levels                  , count_fixed<4>  )         \
x(0x7480, IFD_SONY_SR2, SSHORT   , int16_t    , wb_rgb_levels_daylight_v1  , count_limvar<4> )         \
x(0x7481, IFD_SONY_SR2, SSHORT   , int16_t    , wb_rgb_levels_cloudy_v1    , count_limvar<4> )         \
x(0x7482, IFD_SONY_SR2, SSHORT   , int16_t    , wb_rgb_levels_tungsten_v1  , count_limvar<4> )         \
x(0x7483, IFD_SONY_SR2, SSHORT   , int16_t    , wb_rgb_levels_flash_v1     , count_limvar<4> )         \
x(0x7484, IFD_SONY_SR2, SSHORT   , int16_t    , wb_rgb_levels_4500k_v1     , count_limvar<4> )         \
x(0x7486, IFD_SONY_SR2, SSHORT   , int16_t    , wb_rgb_levels_fluorescent_v1, count_limvar<4> )        \
x(0x74a0, IFD_SONY_SR2, RATIONAL , rational64u, max_aperture_at_max_focal  , count_scalar    )         \
x(0x74a1, IFD_SONY_SR2, RATIONAL , rational64u, max_aperture_at_min_focal  , count_scalar    )         \
x(0x74a2, IFD_SONY_SR2, RATIONAL , rational64u, max_focal_length           , count_scalar    )         \
x(0x74a3, IFD_SONY_SR2, RATIONAL , rational64u, min_focal_length           , count_scalar    )         \
x(0x7820, IFD_SONY_SR2, SSHORT   , int16_t    , wb_rgb_levels_daylight     , count_limvar<4> )         \
x(0x7821, IFD_SONY_SR2, SSHORT   , int16_t    , wb_rgb_levels_cloudy       , count_limvar<4> )         \
x(0x7822, IFD_SONY_SR2, SSHORT   , int16_t    , wb_rgb_levels_tungsten     , count_limvar<4> )         \
x(0x7823, IFD_SONY_SR2, SSHORT   , int16_t    , wb_rgb_levels_flash        , count_limvar<4> )         \
x(0x7824, IFD_SONY_SR2, SSHORT   , int16_t    , wb_rgb_levels_4500k        , count_limvar<4> )         \
x(0x7825, IFD_SONY_SR2, SSHORT   , int16_t    , wb_rgb_levels_shade        , count_limvar<4> )         \
x(0x7826, IFD_SONY_SR2, SSHORT   , int16_t    , wb_rgb_levels_fluorescent  , count_limvar<4> )         \
x(0x7827, IFD_SONY_SR2, SSHORT   , int16_t    , wb_rgb_levels_fluorescent_p1, count_limvar<4> )        \
x(0x7828, IFD_SONY_SR2, SSHORT   , int16_t    , wb_rgb_levels_fluorescent_p2, count_limvar<4> )        \
x(0x7829, IFD_SONY_SR2, SSHORT   , int16_t    , wb_rgb_levels_fluorescent_m1, count_limvar<4> )        \
x(0x782a, IFD_SONY_SR2, SSHORT   , int16_t    , wb_rgb_levels_8500k        , count_limvar<4> )         \
x(0x782b, IFD_SONY_SR2, SSHORT   , int16_t    , wb_rgb_levels_6000k        , count_limvar<4> )         \
x(0x782c, IFD_SONY_SR2, SSHORT   , int16_t    , wb_rgb_levels_3200k        , count_limvar<4> )         \
x(0x782d, IFD_SONY_SR2, SSHORT   , int16_t    , wb_rgb_levels_2500k        , count_limvar<4> )         \
x(0x787f, IFD_SONY_SR2, SHORT    , uint16_t   , white_level                , count_limvar<3> )

// clang-format on

namespace nexif {

namespace makernote::sony {

NEXIF_DECLARE_TAG_INFO;
NEXIF_MAKE_TO_STRING(NEXIF_ALL_SONY_SR2_TAGS);
NEXIF_ALL_SONY_SR2_TAGS(NEXIF_TEMPLATE_TAG_INFO);
NEXIF_MAKE_TAG_ENUM(NEXIF_ALL_SONY_SR2_TAGS);
NEXIF_MAKE_TAG_CMP;

namespace {

inline uint32_t load_u32_be(const char *p)
{
  const uint8_t *b = (const uint8_t *)p;
  return uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | uint32_t(b[3]);
}

inline void store_u32_be(char *p, uint32_t v)
{
  uint8_t *b = (uint8_t *)p;
  b[0] = uint8_t(v >> 24), b[1] = uint8_t(v >> 16), b[2] = uint8_t(v >> 8), b[3] = uint8_t(v);
}

/// Sony's SR2 cipher (dcraw's sony_decrypt): the words, big-endian, XOR'ed
/// with a pad that a linear congruential generator seeds from the key.
void decrypt(const char *src, char *dst, uint32_t num_words, uint32_t key)
{
  uint32_t pad[128];
  for (int i = 0; i < 4; ++i) {
    pad[i] = key = key * 48828125u + 1u;
  }
  pad[3] = pad[3] << 1 | (pad[0] ^ pad[2]) >> 31;
  for (int i = 4; i < 127; ++i) {
    pad[i] = (pad[i - 4] ^ pad[i - 2]) << 1 | (pad[i - 3] ^ pad[i - 1]) >> 31;
  }
  for (uint32_t i = 0, p = 127; i < num_words; ++i, ++p) {
    pad[p & 127] = pad[(p + 1) & 127] ^ pad[(p + 65) & 127];
    store_u32_be(dst + 4 * i, load_u32_be(src + 4 * i) ^ pad[p & 127]);
  }
}

/// A white balance as multipliers per channel (green counted `g_count` times
/// in `g_sum`), turned into a neutral: green over the channel, so green is 1.
Tag<vla<rational64u, 4>> neutral_from_levels(int32_t r, int32_t g_sum, int32_t g_count, int32_t b, uint16_t parsed_from)
{
  Tag<vla<rational64u, 4>> t;
  if (r <= 0 || g_sum <= 0 || b <= 0) {
    return t;
  }
  t.value.push_back({uint32_t(g_sum), uint32_t(g_count * r)});
  t.value.push_back({1, 1});
  t.value.push_back({uint32_t(g_sum), uint32_t(g_count * b)});
  t.is_set = true;
  t.parsed_from = parsed_from;
  return t;
}

/// The first `n` values of a SHORT or SSHORT entry; false when it has fewer.
ParseResult<bool> read_shorts(Reader &r, const tiff::ifd_entry &entry, int16_t *out, uint32_t n)
{
  using tiff::DType;
  if ((entry.type != DType::SHORT && entry.type != DType::SSHORT) || entry.count < n) {
    LOG_WARNING(r, "Unexpected type or count", to_str(entry.tag, IFD_SONY_SR2));
    return false;
  }
  for (uint32_t i = 0; i < n; ++i) {
    DECL_OR_RETURN(int16_t, v, tiff::fetch_entry_value<int16_t>(entry, i, r));
    out[i] = v;
  }
  return true;
}

/// A focal length or aperture: the type differs between bodies.
ParseResult<rational64u> read_real(Reader &r, const tiff::ifd_entry &entry)
{
  using tiff::DType;
  switch (entry.type) {
    case DType::RATIONAL: return tiff::fetch_entry_value<rational64u>(entry, 0, r);
    case DType::SHORT: {
      DECL_OR_RETURN(uint16_t, v, tiff::fetch_entry_value<uint16_t>(entry, 0, r));
      return rational64u{v, 1};
    }
    case DType::LONG: {
      DECL_OR_RETURN(uint32_t, v, tiff::fetch_entry_value<uint32_t>(entry, 0, r));
      return rational64u{v, 1};
    }
    case DType::FLOAT: {
      DECL_OR_RETURN(float, v, tiff::fetch_entry_value<float>(entry, 0, r));
      return double_to_rational64u(v);
    }
    default: return PARSE_ERROR(CORRUPT_DATA, "Unexpected type", to_str(entry.tag, IFD_SONY_SR2));
  }
}

std::optional<ParseError> parse_sr2_sub_ifd(Reader &r, ExifData &data, SonyMakernote &mn, uint32_t offset)
{
  RETURN_IF_OPT_ERROR(r.seek(offset));
  uint16_t num_entries = r.read_u16();
  DEBUG_PRINT("Sony SR2SubIFD: %d entries", num_entries);
  Indenter indenter;
  ASSERT_OR_PARSE_ERROR(offset + 2 + num_entries * tiff::ifd_entry::BINARY_SIZE <= r.file_length, CORRUPT_DATA, "SR2SubIFD out of bounds", nullptr);

  WhiteBalancePresets &presets = data.white_balance_presets;
  for (int i = 0; i < num_entries; ++i) {
    tiff::ifd_entry entry = tiff::read_ifd_entry(r);
    const char *tag_str = to_str(entry.tag, IFD_SONY_SR2);
    debug_print_ifd_entry(r, entry, tag_str);

#define PARSE_SONY_TAG(_name) NEXIF_PARSE_TAG(mn, _name, entry, IFD_SONY_SR2)
    PARSE_SONY_TAG(black_level);
    PARSE_SONY_TAG(white_level);
    PARSE_SONY_TAG(wb_levels);
    PARSE_SONY_TAG(wb_levels_auto);
#undef PARSE_SONY_TAG

    // The older bodies: GRBG levels, and a black level in R, G, B, G order.
    if (entry.tag == tag_wb_grbg_levels::TagId || entry.tag == tag_wb_grbg_levels_auto::TagId) {
      int16_t v[4];
      DECL_OR_RETURN(bool, ok, read_shorts(r, entry, v, 4));
      if (ok) {
        Tag<std::array<int16_t, 4>> &dst = entry.tag == tag_wb_grbg_levels::TagId ? mn.wb_levels : mn.wb_levels_auto;
        dst = std::array<int16_t, 4>{v[1], v[0], v[3], v[2]};
        dst.parsed_from = entry.tag;
      }
      continue;
    }
    if (entry.tag == tag_black_level_rgbg::TagId) {
      int16_t v[4];
      DECL_OR_RETURN(bool, ok, read_shorts(r, entry, v, 4));
      if (ok) {
        mn.black_level = std::array<uint16_t, 4>{uint16_t(v[0]), uint16_t(v[1]), uint16_t(v[3]), uint16_t(v[2])};
        mn.black_level.parsed_from = entry.tag;
      }
      continue;
    }

    // Lens ranges.
    const auto parse_real = [&](Tag<rational64u> &dst) {
      if (auto v = read_real(r, entry)) {
        dst = v.value();
        dst.parsed_from = entry.tag;
      } else {
        LOG_WARNING(r, v.error().message, v.error().what);
      }
    };
    if (entry.tag == tag_min_focal_length::TagId) {
      parse_real(mn.min_focal_length);
      continue;
    }
    if (entry.tag == tag_max_focal_length::TagId) {
      parse_real(mn.max_focal_length);
      continue;
    }
    if (entry.tag == tag_max_aperture_at_min_focal::TagId) {
      parse_real(mn.max_aperture_at_min_focal);
      continue;
    }
    if (entry.tag == tag_max_aperture_at_max_focal::TagId) {
      parse_real(mn.max_aperture_at_max_focal);
      continue;
    }

    // The white balance presets: R, G, B levels (and a fourth value on the
    // older bodies). ExifTool gives the fluorescent ones' temperatures.
    Tag<vla<rational64u, 4>> *preset = nullptr;
    uint16_t kelvin = 0;
    // clang-format off
    switch (entry.tag) {
      case tag_wb_rgb_levels_daylight_v1::TagId:
      case tag_wb_rgb_levels_daylight::TagId:          preset = &presets.daylight; break;
      case tag_wb_rgb_levels_cloudy_v1::TagId:
      case tag_wb_rgb_levels_cloudy::TagId:            preset = &presets.cloudy; break;
      case tag_wb_rgb_levels_tungsten_v1::TagId:
      case tag_wb_rgb_levels_tungsten::TagId:          preset = &presets.tungsten; break;
      case tag_wb_rgb_levels_flash_v1::TagId:
      case tag_wb_rgb_levels_flash::TagId:             preset = &presets.flash; break;
      case tag_wb_rgb_levels_shade::TagId:             preset = &presets.shade; break;
      case tag_wb_rgb_levels_fluorescent_v1::TagId:
      case tag_wb_rgb_levels_fluorescent::TagId:       preset = &presets.fluorescent_cool_white; break;  // ~4000 K
      case tag_wb_rgb_levels_fluorescent_p1::TagId:    preset = &presets.fluorescent_day_white; break;   // ~5000 K
      case tag_wb_rgb_levels_fluorescent_p2::TagId:    preset = &presets.fluorescent_daylight; break;    // ~6500 K
      case tag_wb_rgb_levels_fluorescent_m1::TagId:    preset = &presets.fluorescent_white; break;       // ~3500 K
      case tag_wb_rgb_levels_4500k_v1::TagId:
      case tag_wb_rgb_levels_4500k::TagId:             kelvin = 4500; break;
      case tag_wb_rgb_levels_8500k::TagId:             kelvin = 8500; break;
      case tag_wb_rgb_levels_6000k::TagId:             kelvin = 6000; break;
      case tag_wb_rgb_levels_3200k::TagId:             kelvin = 3200; break;
      case tag_wb_rgb_levels_2500k::TagId:             kelvin = 2500; break;
    }
    // clang-format on
    if (preset || kelvin) {
      int16_t l[3];
      DECL_OR_RETURN(bool, ok, read_shorts(r, entry, l, 3));
      if (!ok) {
        continue;
      }
      Tag<vla<rational64u, 4>> neutral = neutral_from_levels(l[0], l[1], 1, l[2], entry.tag);
      if (preset && !preset->is_set) {
        *preset = neutral;
      } else if (kelvin && neutral.is_set && presets.kelvin.num < presets.kelvin.values.size()) {
        presets.kelvin.push_back({kelvin, neutral.value});
      }
      continue;
    }
  }

  if (mn.wb_levels && !data.as_shot_neutral) {
    const auto &l = mn.wb_levels.value;
    data.as_shot_neutral = neutral_from_levels(l[0], l[1] + l[2], 2, l[3], mn.wb_levels.parsed_from);
  }
  if (mn.wb_levels_auto && !data.auto_neutral) {
    const auto &l = mn.wb_levels_auto.value;
    data.auto_neutral = neutral_from_levels(l[0], l[1] + l[2], 2, l[3], mn.wb_levels_auto.parsed_from);
  }
  return std::nullopt;
}

}  // namespace

std::optional<ParseError> parse_sr2_private(Reader &r, ExifData &data, uint32_t offset)
{
  DEBUG_PRINT("Parse Sony SR2Private at %u", offset);
  Indenter indenter;
  ASSERT_OR_PARSE_ERROR(uint64_t(offset) + 6 <= r.file_length, CORRUPT_DATA, "SR2Private out of bounds", nullptr);
  if (std::memcmp(r.data + offset, "\0MR", 3) == 0) {
    // The A100 writes an MRW block here instead.
    DEBUG_PRINT("SR2Private is an MRW block: skipped");
    return std::nullopt;
  }

  RETURN_IF_OPT_ERROR(r.seek(offset));
  uint16_t num_entries = r.read_u16();
  ASSERT_OR_PARSE_ERROR(uint64_t(offset) + 2 + num_entries * tiff::ifd_entry::BINARY_SIZE <= r.file_length, CORRUPT_DATA, "SR2Private out of bounds", nullptr);

  Tag<uint32_t> sub_offset, sub_length, key;
  for (int i = 0; i < num_entries; ++i) {
    tiff::ifd_entry entry = tiff::read_ifd_entry(r);
    debug_print_ifd_entry(r, entry, to_str(entry.tag, IFD_SONY_SR2));
    if (entry.tag == tag_sr2_sub_ifd_offset::TagId) {
      // Can list more than one: like ExifTool, only the first counts.
      DECL_OR_RETURN(uint32_t, v, tiff::fetch_entry_value<uint32_t>(entry, 0, r));
      sub_offset = v;
    } else if (entry.tag == tag_sr2_sub_ifd_length::TagId) {
      DECL_OR_RETURN(uint32_t, v, tiff::fetch_entry_value<uint32_t>(entry, 0, r));
      sub_length = v;
    } else if (entry.tag == tag_sr2_sub_ifd_key::TagId) {
      // Four bytes, read as one word in the file's byte order.
      ASSERT_OR_PARSE_ERROR(entry.size() == 4, CORRUPT_DATA, "SR2SubIFDKey is not four bytes", nullptr);
      DECL_OR_RETURN(uint32_t, v, tiff::fetch_entry_value_raw_offset<uint32_t>(entry, 0, r));
      key = v;
    }
  }
  if (!sub_offset || !sub_length || !key) {
    LOG_WARNING(r, "SR2Private without the SR2SubIFD's offset, length and key", nullptr);
    return std::nullopt;
  }

  const uint32_t off = sub_offset.value, len = sub_length.value;
  ASSERT_OR_PARSE_ERROR(len >= 2 && uint64_t(off) + len <= r.file_length, CORRUPT_DATA, "SR2SubIFD out of bounds", nullptr);

  // The SR2SubIFD's offsets are absolute: decrypt it in place in a copy of the
  // file up to its end (it sits in the metadata, near the start of the file).
  std::unique_ptr<char[]> buffer(new char[size_t(off) + len]);
  std::memcpy(buffer.get(), r.data, off);
  decrypt(r.data + off, buffer.get() + off, len / 4, key.value);
  std::memcpy(buffer.get() + off + (len & ~3u), r.data + off + (len & ~3u), len & 3u);

  Reader sr(r.warnings);
  sr.data = buffer.get();
  sr.file_length = size_t(off) + len;
  sr.byte_order = r.byte_order;
  sr.strict_mode = r.strict_mode;
  sr.file_type = r.file_type;
  sr.file_type_variant = r.file_type_variant;
  sr.exif_data = &data;

  SonyMakernote *mn = std::get_if<SonyMakernote>(&data.makernote);
  if (!mn) {
    mn = &data.makernote.emplace<SonyMakernote>();
  }
  return parse_sr2_sub_ifd(sr, data, *mn, off);
}

void finish(ExifData &data)
{
  const SonyMakernote *mn = std::get_if<SonyMakernote>(&data.makernote);
  if (!mn) {
    return;
  }

  // The EXIF LensSpecification wins; these only fill in when it is missing.
  if (mn->min_focal_length && mn->max_focal_length && !data.exif.lens_specification) {
    data.exif.lens_specification = std::array<rational64u, 4>{
      mn->min_focal_length.value,
      mn->max_focal_length.value,
      mn->max_aperture_at_min_focal.is_set ? mn->max_aperture_at_min_focal.value : rational64u{0, 0},
      mn->max_aperture_at_max_focal.is_set ? mn->max_aperture_at_max_focal.value : rational64u{0, 0},
    };
    data.exif.lens_specification.parsed_from = mn->min_focal_length.parsed_from;
  }

  ImageData *raw = nullptr;
  for (int i = 0; i < data.num_images; ++i) {
    if (data.images[i].type == FULL_RESOLUTION) {
      raw = &data.images[i];
      break;
    }
  }
  if (!raw) {
    return;
  }

  // The lens corrections, as darktable decodes them (src/iop/lens.cc): n
  // knots at radius (i + 0.5) / (n - 1) of the half diagonal of the image
  // shown (the default crop); distortion 1 + d / 2^14, the red and blue
  // radius further times 1 + c / 2^21, the brightness
  // 2^(0.5 - 2^(v / 2^13 - 1)).
  const auto &dp = mn->distortion_corr_params;
  const auto &cp = mn->chromatic_aberration_corr_params;
  const auto &vp = mn->vignetting_corr_params;
  const uint32_t n = dp && dp.value.num > 0 ? uint32_t(dp.value.values[0]) : 0;
  if (n >= 2 && n <= RadialLensCorrection::max_knots && dp.value.num >= n + 1 && raw->image_width && raw->image_height) {
    RadialLensCorrection lc;
    lc.num_knots = n;
    if (raw->default_crop_origin && raw->default_crop_size) {
      lc.ref_x = float(raw->default_crop_origin.value[0]);
      lc.ref_y = float(raw->default_crop_origin.value[1]);
      lc.ref_width = float(raw->default_crop_size.value[0]);
      lc.ref_height = float(raw->default_crop_size.value[1]);
    } else {
      lc.ref_width = float(raw->image_width.value);
      lc.ref_height = float(raw->image_height.value);
    }
    lc.has_distortion = true;
    for (uint32_t i = 0; i < n; ++i) {
      lc.radius[i] = (float(i) + 0.5f) / float(n - 1);
      lc.distortion[i] = float(dp.value.values[i + 1]) / float(1 << 14) + 1.0f;
    }
    if (cp && cp.value.num >= 2 * n + 1 && uint32_t(cp.value.values[0]) == 2 * n) {
      lc.has_chromatic_aberration = true;
      for (uint32_t i = 0; i < n; ++i) {
        lc.ca_red[i] = float(cp.value.values[i + 1]) / float(1 << 21) + 1.0f;
        lc.ca_blue[i] = float(cp.value.values[n + i + 1]) / float(1 << 21) + 1.0f;
      }
    }
    if (vp && vp.value.num >= n + 1 && uint32_t(vp.value.values[0]) == n) {
      lc.has_vignetting = true;
      // darktable divides the raw by this before the warp: a curve over the raw's
      // radius, at the same knots. Ours is over the output radius: the raw's
      // brightness at r * distortion.
      float raw_vignetting[RadialLensCorrection::max_knots];
      for (uint32_t i = 0; i < n; ++i) {
        raw_vignetting[i] = std::exp2(0.5f - std::exp2(float(vp.value.values[i + 1]) / float(1 << 13) - 1.0f));
      }
      for (uint32_t i = 0; i < n; ++i) {
        const float r = lc.radius[i] * lc.distortion[i];
        uint32_t j = 1;
        while (j < n - 1 && lc.radius[j] < r) {
          ++j;
        }
        const float t = std::clamp((r - lc.radius[j - 1]) / (lc.radius[j] - lc.radius[j - 1]), 0.0f, 1.0f);
        lc.vignetting[i] = r <= lc.radius[0] ? raw_vignetting[0] : raw_vignetting[j - 1] + t * (raw_vignetting[j] - raw_vignetting[j - 1]);
      }
    }
    data.lens_correction = lc;
    data.lens_correction.parsed_from = dp.parsed_from;
  }

  // The SR2 levels are on a 14-bit scale; as rawspeed, bring them to that of
  // 12-bit raws.
  const int shift = (raw->bits_per_sample && raw->bits_per_sample.value.num > 0 && raw->bits_per_sample.value.values[0] == 12) ? 2 : 0;
  // Sony's sensors are RGGB from the raw's origin: R, G, G, B are the 2x2
  // positions row by row (as rawspeed takes them).
  if (mn->black_level && !raw->black_level) {
    std::array<uint16_t, 4> bl;
    for (int i = 0; i < 4; ++i) {
      bl[i] = mn->black_level.value[i] >> shift;
    }
    raw->black_level = bl;
    raw->black_level.parsed_from = mn->black_level.parsed_from;
  }
  if (mn->white_level && mn->white_level.value.num > 0 && !raw->white_level) {
    // One clipping level for all channels: the lowest (they are equal on every body seen).
    uint16_t wl = mn->white_level.value.values[0];
    for (uint32_t i = 1; i < mn->white_level.value.num; ++i) {
      wl = std::min(wl, mn->white_level.value.values[i]);
    }
    raw->white_level = uint16_t(wl >> shift);
    raw->white_level.parsed_from = mn->white_level.parsed_from;
  }
}

}  // namespace makernote::sony

}  // namespace nexif
