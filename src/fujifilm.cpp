#include "neonexif/neonexif.hpp"
#include "neonexif/tiff.hpp"
#include "neonexif/tag_helpers.hpp"
#include "sub_ifds.hpp"

#include <cmath>

// A RAF file is a header ("FUJIFILMCCD-RAW ...") that points to three blocks:
// the embedded JPEG (whose EXIF has Fuji's maker note), the RAF directory (a
// count, then tag, length, value; big-endian: the raw image's geometry and, on
// the older bodies, the white balance and its presets) and the FujiIFD (on the
// newer bodies a TIFF structure: the white balance and the lens corrections;
// on the older ones the raw data itself).

// clang-format off

constexpr static uint16_t IFD_MAKERNOTE_FUJIFILM = 0x100;
constexpr static uint16_t IFD_FUJIFILM_RAF = 0x200;

#define NEXIF_ALL_FUJIFILM_TAGS(x)                                                                          \
x(0x0010, IFD_MAKERNOTE_FUJIFILM, ASCII    , CharData   , internal_serial_number       , count_string    )  \
x(0x104d, IFD_MAKERNOTE_FUJIFILM, SHORT    , uint16_t   , crop_mode                    , count_scalar    )  \
x(0xf000, IFD_FUJIFILM_RAF      , LONG     , uint32_t   , fuji_ifd                     , count_scalar    )  \
x(0xf001, IFD_FUJIFILM_RAF      , LONG     , uint32_t   , raw_image_full_width         , count_scalar    )  \
x(0xf002, IFD_FUJIFILM_RAF      , LONG     , uint32_t   , raw_image_full_height        , count_scalar    )  \
x(0xf00b, IFD_FUJIFILM_RAF      , SRATIONAL, rational64s, geometric_distortion_params  , count_var       )  \
x(0xf00c, IFD_FUJIFILM_RAF      , LONG     , uint32_t   , wb_grb_levels_standard       , count_fixed<8>  )  \
x(0xf00d, IFD_FUJIFILM_RAF      , LONG     , uint32_t   , wb_grb_levels_auto           , count_fixed<3>  )  \
x(0xf00e, IFD_FUJIFILM_RAF      , LONG     , uint32_t   , wb_grb_levels                , count_fixed<3>  )  \
x(0xf00f, IFD_FUJIFILM_RAF      , SRATIONAL, rational64s, chromatic_aberration_params  , count_var       )  \
x(0xf010, IFD_FUJIFILM_RAF      , SRATIONAL, rational64s, vignetting_params            , count_var       )

// clang-format on

namespace nexif {

namespace makernote::fujifilm {

NEXIF_DECLARE_TAG_INFO;
NEXIF_MAKE_TO_STRING(NEXIF_ALL_FUJIFILM_TAGS);
NEXIF_ALL_FUJIFILM_TAGS(NEXIF_TEMPLATE_TAG_INFO);
NEXIF_MAKE_TAG_ENUM(NEXIF_ALL_FUJIFILM_TAGS);
NEXIF_MAKE_TAG_CMP;

namespace {

// The RAF directory's tags (ExifTool's FujiFilm::RAF table).
constexpr uint16_t RAF_RAW_IMAGE_FULL_SIZE = 0x0100;     // height, width
constexpr uint16_t RAF_RAW_IMAGE_CROP_TOP_LEFT = 0x0110;  // top, left
constexpr uint16_t RAF_RAW_IMAGE_CROPPED_SIZE = 0x0111;   // height, width
constexpr uint16_t RAF_WB_GRGB_LEVELS_AUTO = 0x2000;
constexpr uint16_t RAF_WB_GRGB_LEVELS_DAYLIGHT = 0x2100;
constexpr uint16_t RAF_WB_GRGB_LEVELS_SHADE = 0x2200;  // ExifTool: "Cloudy"; Fuji's menus and LibRaw: shade.
constexpr uint16_t RAF_WB_GRGB_LEVELS_DAYLIGHT_FLUOR = 0x2300;
constexpr uint16_t RAF_WB_GRGB_LEVELS_DAY_WHITE_FLUOR = 0x2301;
constexpr uint16_t RAF_WB_GRGB_LEVELS_WHITE_FLUOR = 0x2302;
constexpr uint16_t RAF_WB_GRGB_LEVELS_WARM_WHITE_FLUOR = 0x2310;
constexpr uint16_t RAF_WB_GRGB_LEVELS_LIVING_ROOM_WARM_WHITE_FLUOR = 0x2311;
constexpr uint16_t RAF_WB_GRGB_LEVELS_TUNGSTEN = 0x2400;
constexpr uint16_t RAF_WB_GRGB_LEVELS_FLASH = 0x2410;  // LibRaw (ExifTool doesn't name it).
constexpr uint16_t RAF_WB_GRGB_LEVELS = 0x2ff0;
constexpr uint16_t RAF_DATA = 0xc000;

/// The RAFData of the bodies whose block is 4096 bytes (X-A3 and later X-A, X-T100, X-T200, XF10; as LibRaw
/// reads it): at 0x200, 42 records of six little-endian int32: Fuji's white balance
/// code, a colour temperature (0 for the named ones), R / 2, G, G, B / 2.
constexpr uint32_t RAF_DATA_4K_SIZE = 4096;
constexpr uint32_t RAF_DATA_4K_WB_TABLE = 0x200;
constexpr uint32_t RAF_DATA_4K_WB_RECORDS = 42;

inline uint32_t load_u32_be(const char *p)
{
  const uint8_t *b = (const uint8_t *)p;
  return uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | uint32_t(b[3]);
}

inline uint16_t load_u16_be(const char *p)
{
  const uint8_t *b = (const uint8_t *)p;
  return uint16_t(b[0] << 8 | b[1]);
}

inline int32_t load_s32_le(const char *p)
{
  const uint8_t *b = (const uint8_t *)p;
  return int32_t(uint32_t(b[0]) | uint32_t(b[1]) << 8 | uint32_t(b[2]) << 16 | uint32_t(b[3]) << 24);
}

FujifilmMakernote &get_makernote(ExifData &data)
{
  if (FujifilmMakernote *mn = std::get_if<FujifilmMakernote>(&data.makernote)) {
    return *mn;
  }
  return data.makernote.emplace<FujifilmMakernote>();
}

/// A white balance as multipliers per channel (green counted `g_count` times
/// in `g_sum`), as a neutral: green over the channel, so green is 1.
Tag<vla<rational64u, 4>> neutral_from_levels(uint32_t r, uint32_t g_sum, uint32_t g_count, uint32_t b, uint16_t parsed_from)
{
  Tag<vla<rational64u, 4>> t;
  if (r == 0 || g_sum == 0 || b == 0) {
    return t;
  }
  t.value.push_back({g_sum, g_count * r});
  t.value.push_back({1, 1});
  t.value.push_back({g_sum, g_count * b});
  t.is_set = true;
  t.parsed_from = parsed_from;
  return t;
}

/// The colour temperature of an EXIF LightSource standard illuminant; 0 for the others.
uint16_t standard_illuminant_kelvin(uint32_t light_source)
{
  switch (light_source) {
    case 17: return 2856;  // A
    case 18: return 4874;  // B
    case 19: return 6774;  // C
    case 20: return 5503;  // D55
    case 21: return 6504;  // D65
    case 22: return 7504;  // D75
    case 23: return 5003;  // D50
    default: return 0;
  }
}

std::optional<ParseError> parse_raf_directory(Reader &r, ExifData &data, FujifilmMakernote &mn, uint32_t dir, uint32_t dir_length)
{
  ASSERT_OR_PARSE_ERROR(dir_length >= 4 && uint64_t(dir) + dir_length <= r.file_length, CORRUPT_DATA, "RAF directory out of bounds", nullptr);
  const char *p = r.data + dir;
  const char *end = p + dir_length;
  const uint32_t num_entries = load_u32_be(p);
  p += 4;
  DEBUG_PRINT("RAF directory at %u: %u entries", dir, num_entries);
  Indenter indenter;

  WhiteBalancePresets &presets = data.white_balance_presets;
  for (uint32_t i = 0; i < num_entries; ++i) {
    ASSERT_OR_PARSE_ERROR(end - p >= 4, CORRUPT_DATA, "RAF directory entry out of bounds", nullptr);
    const uint16_t tag = load_u16_be(p);
    const uint16_t length = load_u16_be(p + 2);
    const char *v = p + 4;
    p = v + length;
    ASSERT_OR_PARSE_ERROR(p <= end, CORRUPT_DATA, "RAF directory value out of bounds", nullptr);
    DEBUG_PRINT("RAF tag 0x%04x, %u bytes", tag, length);

    const auto read_pair = [&](Tag<std::array<uint16_t, 2>> &dst) {
      // Written height (or top) first: stored as x, y.
      if (length >= 4) {
        dst = std::array<uint16_t, 2>{load_u16_be(v + 2), load_u16_be(v)};
        dst.parsed_from = tag;
      }
    };
    // Each white balance: G, R, G, B (repeated, the same, on the bodies seen).
    Tag<vla<rational64u, 4>> *preset = nullptr;
    Tag<std::array<uint16_t, 4>> *levels = nullptr;
    // clang-format off
    switch (tag) {
      case RAF_RAW_IMAGE_FULL_SIZE:      read_pair(mn.raw_image_full_size); break;
      case RAF_RAW_IMAGE_CROP_TOP_LEFT:  read_pair(mn.raw_image_crop_origin); break;
      case RAF_RAW_IMAGE_CROPPED_SIZE:   read_pair(mn.raw_image_crop_size); break;
      case RAF_WB_GRGB_LEVELS:           levels = &mn.wb_grgb_levels; break;
      case RAF_WB_GRGB_LEVELS_AUTO:      levels = &mn.wb_grgb_levels_auto; break;
      case RAF_WB_GRGB_LEVELS_DAYLIGHT:                       preset = &presets.daylight; break;
      case RAF_WB_GRGB_LEVELS_SHADE:                          preset = &presets.shade; break;
      case RAF_WB_GRGB_LEVELS_TUNGSTEN:                       preset = &presets.tungsten; break;
      case RAF_WB_GRGB_LEVELS_FLASH:                          preset = &presets.flash; break;
      // Fuji names its fluorescent lights as JIS Z 9112 does; EXIF's classes are the same five.
      case RAF_WB_GRGB_LEVELS_DAYLIGHT_FLUOR:                 preset = &presets.fluorescent_daylight; break;    // D
      case RAF_WB_GRGB_LEVELS_DAY_WHITE_FLUOR:                preset = &presets.fluorescent_day_white; break;   // N
      case RAF_WB_GRGB_LEVELS_WHITE_FLUOR:                    preset = &presets.fluorescent_cool_white; break;  // W
      case RAF_WB_GRGB_LEVELS_WARM_WHITE_FLUOR:               preset = &presets.fluorescent_white; break;       // WW
      case RAF_WB_GRGB_LEVELS_LIVING_ROOM_WARM_WHITE_FLUOR:   preset = &presets.fluorescent_warm_white; break;  // L
    }
    // clang-format on
    if ((levels || preset) && length >= 8) {
      const uint16_t g0 = load_u16_be(v), r0 = load_u16_be(v + 2), g1 = load_u16_be(v + 4), b0 = load_u16_be(v + 6);
      if (levels) {
        *levels = std::array<uint16_t, 4>{g0, r0, g1, b0};
        levels->parsed_from = tag;
      } else {
        *preset = neutral_from_levels(r0, uint32_t(g0) + g1, 2, b0, tag);
      }
      continue;
    }

    if (tag == RAF_DATA && length == RAF_DATA_4K_SIZE) {
      for (uint32_t k = 0; k < RAF_DATA_4K_WB_RECORDS; ++k) {
        const char *rec = v + RAF_DATA_4K_WB_TABLE + k * 24;
        const int32_t code = load_s32_le(rec), kelvin = load_s32_le(rec + 4);
        const int32_t red = load_s32_le(rec + 8) * 2, green = load_s32_le(rec + 12), blue = load_s32_le(rec + 20) * 2;
        if (kelvin != 0 || red <= 0 || green <= 0 || blue <= 0) {
          continue;  // The colour temperature table (31 entries) doesn't fit the presets' eight.
        }
        // Fuji's white balance codes: 0 auto, 1 daylight, 2 incandescent, 6 custom, 8 shade,
        // 10, 11, 12 fluorescent D, N, W, 35 underwater, 82 and 83 standard A and D65 (also in the FujiIFD).
        Tag<vla<rational64u, 4>> *named = nullptr;
        // clang-format off
        switch (code) {
          case 1:  named = &presets.daylight; break;
          case 2:  named = &presets.tungsten; break;
          case 8:  named = &presets.shade; break;
          case 10: named = &presets.fluorescent_daylight; break;
          case 11: named = &presets.fluorescent_day_white; break;
          case 12: named = &presets.fluorescent_cool_white; break;
        }
        // clang-format on
        if (named && !named->is_set) {
          *named = neutral_from_levels(uint32_t(red), uint32_t(green), 1, uint32_t(blue), tag);
        }
      }
    }
  }
  return std::nullopt;
}

/// A signed rational array as floats; false (and a warning) when it doesn't fit.
template <uint8_t N>
ParseResult<bool> read_params(Reader &r, const tiff::ifd_entry &entry, Tag<vla<float, N>> &dst)
{
  if (entry.type != tiff::DType::SRATIONAL || entry.count > uint32_t(N)) {
    LOG_WARNING(r, "Unexpected type or count", to_str(entry.tag, IFD_FUJIFILM_RAF));
    return false;
  }
  dst.value.num = 0;
  for (uint32_t i = 0; i < entry.count; ++i) {
    DECL_OR_RETURN(rational64s, v, tiff::fetch_entry_value<rational64s>(entry, i, r));
    dst.value.push_back(v.denom ? float(v.num) / float(v.denom) : 0.0f);
  }
  dst.is_set = true;
  dst.parsed_from = entry.tag;
  return true;
}

std::optional<ParseError> parse_fuji_ifd(Reader &r, ExifData &data, FujifilmMakernote &mn, uint32_t offset, int depth)
{
  RETURN_IF_OPT_ERROR(r.seek(offset));
  ASSERT_OR_PARSE_ERROR(uint64_t(offset) + 2 <= r.file_length, CORRUPT_DATA, "FujiIFD out of bounds", nullptr);
  const uint16_t num_entries = r.read_u16();
  ASSERT_OR_PARSE_ERROR(uint64_t(offset) + 2 + num_entries * tiff::ifd_entry::BINARY_SIZE <= r.file_length, CORRUPT_DATA, "FujiIFD out of bounds", nullptr);
  DEBUG_PRINT("FujiIFD at %u: %d entries", offset, num_entries);
  Indenter indenter;

  for (int i = 0; i < num_entries; ++i) {
    if (r.read_u16() == tag_fuji_ifd::TagId) {
      // Of type IFD (13, which read_ifd_entry doesn't know): the offset of the sub-IFD with the tags below.
      RETURN_IF_OPT_ERROR(r.skip(6));
      const uint32_t sub_ifd = r.read_u32();
      const int mark = r.ptr;
      if (depth == 0) {
        if (auto error = parse_fuji_ifd(r, data, mn, sub_ifd, depth + 1)) {
          LOG_WARNING(r, error->message, error->what);
        }
      }
      r.ptr = mark;
      continue;
    }
    r.ptr -= 2;
    tiff::ifd_entry entry = tiff::read_ifd_entry(r);
    debug_print_ifd_entry(r, entry, to_str(entry.tag, IFD_FUJIFILM_RAF));
    const bool width = entry.tag == tag_raw_image_full_width::TagId, height = entry.tag == tag_raw_image_full_height::TagId;
    if ((width || height) && (!mn.raw_image_full_size || mn.raw_image_full_size.parsed_from >= tag_raw_image_full_width::TagId)) {
      // Only when the RAF directory lacks the full size (the HS10).
      DECL_OR_RETURN(uint32_t, v, tiff::fetch_entry_value<uint32_t>(entry, 0, r));
      mn.raw_image_full_size.value[width ? 0 : 1] = uint16_t(v);
      mn.raw_image_full_size.is_set = true;
      mn.raw_image_full_size.parsed_from = entry.tag;
      continue;
    }
    if (entry.tag == tag_geometric_distortion_params::TagId) {
      DECL_OR_RETURN(bool, ok, read_params(r, entry, mn.geometric_distortion_params));
      continue;
    }
    if (entry.tag == tag_chromatic_aberration_params::TagId) {
      DECL_OR_RETURN(bool, ok, read_params(r, entry, mn.chromatic_aberration_params));
      continue;
    }
    if (entry.tag == tag_vignetting_params::TagId) {
      DECL_OR_RETURN(bool, ok, read_params(r, entry, mn.vignetting_params));
      continue;
    }
    if (entry.tag == tag_wb_grb_levels::TagId || entry.tag == tag_wb_grb_levels_auto::TagId) {
      Tag<std::array<uint32_t, 3>> &dst = entry.tag == tag_wb_grb_levels::TagId ? mn.wb_grb_levels : mn.wb_grb_levels_auto;
      if (entry.count >= 3) {
        for (int c = 0; c < 3; ++c) {
          DECL_OR_RETURN(uint32_t, v, tiff::fetch_entry_value<uint32_t>(entry, c, r));
          dst.value[c] = v;
        }
        dst.is_set = true;
        dst.parsed_from = entry.tag;
      }
      continue;
    }
    if (entry.tag == tag_wb_grb_levels_standard::TagId) {
      // G, R, B and the EXIF LightSource of a standard illuminant, per illuminant.
      WhiteBalancePresets &presets = data.white_balance_presets;
      for (uint32_t k = 0; k + 4 <= entry.count; k += 4) {
        uint32_t v[4];
        for (int c = 0; c < 4; ++c) {
          DECL_OR_RETURN(uint32_t, x, tiff::fetch_entry_value<uint32_t>(entry, k + c, r));
          v[c] = x;
        }
        const uint16_t kelvin = standard_illuminant_kelvin(v[3]);
        Tag<vla<rational64u, 4>> neutral = neutral_from_levels(v[1], v[0], 1, v[2], entry.tag);
        if (kelvin && neutral.is_set && presets.kelvin.num < presets.kelvin.values.size()) {
          presets.kelvin.push_back({kelvin, neutral.value});
        }
      }
      continue;
    }
  }
  return std::nullopt;
}

/// A curve given at knots k (increasing) with values v, linear between them,
/// constant past the last; before the first knot it goes linearly to
/// `at_zero` at radius 0 (as darktable adds a knot at 0 without correction).
float eval_curve(const float *k, const float *v, uint32_t n, float r, float at_zero)
{
  if (r <= k[0]) {
    return k[0] > 0.0f ? at_zero + (v[0] - at_zero) * (r / k[0]) : v[0];
  }
  for (uint32_t i = 1; i < n; ++i) {
    if (r <= k[i]) {
      const float t = (r - k[i - 1]) / (k[i] - k[i - 1]);
      return v[i - 1] + t * (v[i] - v[i - 1]);
    }
  }
  return v[n - 1];
}

/// The lens corrections as darktable reads them (src/common/exif.cc) and applies
/// them (src/iop/lens.cc, embedded metadata version 2). Each table is a scale,
/// n knots and n values per curve:
///  - The knots are radii in the raw image (before correction): 1 is the half
///    diagonal of the image the camera shows (RawImageCroppedSize). The scale
///    is that half diagonal in pixels divided by n, so it also says what 1 is
///    when the camera crops (1.25x: the knots stay those of the full frame).
///  - Distortion d in percent: the raw at radius k shows what the corrected image
///    shows at k / (1 + d / 100).
///  - Lateral chromatic aberration c, a fraction: red (blue) at k * (1 + c).
///  - Vignetting v in percent: the raw's brightness at k relative to the centre.
/// The bodies before X-Trans IV start at knot 0 and leave out the aberration's
/// knot 0 (it is 0 there); the later ones start at sqrt(1/8): like darktable, the
/// curves start at 0 (no correction) at radius 0.
/// Our knots: those of the three curves (the same ones, on every body but the
/// HS10), moved to the output radius k / (1 + d / 100).
void build_lens_correction(ExifData &data, const FujifilmMakernote &mn)
{
  const auto &dp = mn.geometric_distortion_params;
  const auto &cp = mn.chromatic_aberration_params;
  const auto &vp = mn.vignetting_params;
  if (!dp || !mn.raw_image_crop_size) {
    return;
  }
  const uint32_t nd = (dp.value.num - 1) / 2;
  if (nd < 2 || dp.value.num != 2 * nd + 1) {
    return;
  }
  const float *dk = &dp.value.values[1], *dv = &dp.value.values[1 + nd];
  // Red and blue: n knots, then n values each (then the scale again on the later bodies).
  const uint32_t nc = cp ? (cp.value.num - 1) / 3 : 0;
  const bool has_ca = nc >= 2;
  const float *ck = &cp.value.values[1], *cr = &cp.value.values[1 + nc], *cb = &cp.value.values[1 + 2 * nc];
  const uint32_t nv = vp ? (vp.value.num - 1) / 2 : 0;
  const bool has_vig = nv >= 2 && vp.value.num == 2 * nv + 1;
  const float *vk = &vp.value.values[1], *vv = &vp.value.values[1 + nv];

  // The knots of all curves (and 0), in increasing order; the same radius twice (to
  // the precision the camera writes them) counts once.
  constexpr float same_knot = 1e-4f;
  float knots[RadialLensCorrection::max_knots];
  uint32_t n = 0;
  const auto add_knots = [&](const float *k, uint32_t count) -> bool {
    for (uint32_t j = 0; j < count; ++j) {
      uint32_t at = 0;
      while (at < n && knots[at] < k[j] - same_knot) {
        ++at;
      }
      if (at < n && knots[at] <= k[j] + same_knot) {
        continue;
      }
      if (n == uint32_t(RadialLensCorrection::max_knots)) {
        return false;
      }
      for (uint32_t i = n; i > at; --i) {
        knots[i] = knots[i - 1];
      }
      knots[at] = k[j];
      ++n;
    }
    return true;
  };
  const float zero = 0.0f;
  if (!add_knots(&zero, 1) || !add_knots(dk, nd) || (has_ca && !add_knots(ck, nc)) || (has_vig && !add_knots(vk, nv))) {
    return;
  }
  if (n != nd + (dk[0] > 0.0f ? 1 : 0)) {
    // The aberration on other knots than the distortion: only the HS10, whose JPEG
    // preview doesn't tell whether these curves are read right. Left out.
    return;
  }

  RadialLensCorrection lc;
  lc.num_knots = n;
  // The crop's origin: the RAF directory's, else (the HS10) centred in the raw image.
  const float crop_w = mn.raw_image_crop_size.value[0], crop_h = mn.raw_image_crop_size.value[1];
  float crop_x = 0.0f, crop_y = 0.0f;
  if (mn.raw_image_crop_origin) {
    crop_x = mn.raw_image_crop_origin.value[0], crop_y = mn.raw_image_crop_origin.value[1];
  } else if (mn.raw_image_full_size) {
    crop_x = 0.5f * (float(mn.raw_image_full_size.value[0]) - crop_w), crop_y = 0.5f * (float(mn.raw_image_full_size.value[1]) - crop_h);
  }
  const float half_diagonal = 0.5f * std::sqrt(crop_w * crop_w + crop_h * crop_h);
  // The reference: the shown image's centre, scaled to the half diagonal the camera's knots are
  // relative to (the same rectangle, but for the rounding of the scale, unless the camera crops).
  float scale = dp.value.values[0] * float(nd) / half_diagonal;
  if (std::abs(scale - 1.0f) < 0.005f) {
    scale = 1.0f;
  }
  lc.ref_width = crop_w * scale;
  lc.ref_height = crop_h * scale;
  lc.ref_x = crop_x + 0.5f * (crop_w - lc.ref_width);
  lc.ref_y = crop_y + 0.5f * (crop_h - lc.ref_height);

  lc.has_distortion = true;
  lc.has_chromatic_aberration = has_ca;
  lc.has_vignetting = has_vig;
  for (uint32_t i = 0; i < n; ++i) {
    // The knot's radius in the raw, and where the corrected image shows it: every
    // curve is over that output radius.
    const float k = knots[i];
    const float m = 1.0f + eval_curve(dk, dv, nd, k, 0.0f) / 100.0f;
    lc.radius[i] = k / m;
    lc.distortion[i] = m;
    if (i > 0 && !(lc.radius[i] > lc.radius[i - 1])) {
      return;  // Not monotonic: no sensible curve.
    }
    if (has_ca) {
      lc.ca_red[i] = 1.0f + eval_curve(ck, cr, nc, k, 0.0f);
      lc.ca_blue[i] = 1.0f + eval_curve(ck, cb, nc, k, 0.0f);
    }
    if (has_vig) {
      lc.vignetting[i] = eval_curve(vk, vv, nv, k, 100.0f) / 100.0f;
    }
  }
  data.lens_correction = lc;
  data.lens_correction.parsed_from = dp.parsed_from;
}

}  // namespace

std::optional<ParseError> parse_makernote(Reader &r, ExifData &data)
{
  r.byte_order = std::endian::little;
  RETURN_IF_OPT_ERROR(r.seek(8));
  const uint32_t ifd_offset = r.read_u32();
  ASSERT_OR_PARSE_ERROR(uint64_t(ifd_offset) + 2 <= r.file_length, CORRUPT_DATA, "Fujifilm MakerNote IFD out of bounds", nullptr);
  RETURN_IF_OPT_ERROR(r.seek(ifd_offset));
  const uint16_t num_entries = r.read_u16();
  ASSERT_OR_PARSE_ERROR(uint64_t(ifd_offset) + 2 + num_entries * tiff::ifd_entry::BINARY_SIZE <= r.file_length, CORRUPT_DATA,
                        "Fujifilm MakerNote IFD out of bounds", nullptr);
  DEBUG_PRINT("Fujifilm MakerNote: %d entries", num_entries);
  Indenter indenter;

  FujifilmMakernote &mn = get_makernote(data);
  for (int i = 0; i < num_entries; ++i) {
    tiff::ifd_entry entry = tiff::read_ifd_entry(r);
    debug_print_ifd_entry(r, entry, to_str(entry.tag, IFD_MAKERNOTE_FUJIFILM));
#define PARSE_FUJIFILM_TAG(_name) NEXIF_PARSE_TAG(mn, _name, entry, IFD_MAKERNOTE_FUJIFILM)
    PARSE_FUJIFILM_TAG(internal_serial_number);
    PARSE_FUJIFILM_TAG(crop_mode);
#undef PARSE_FUJIFILM_TAG
  }
  return std::nullopt;
}

}  // namespace makernote::fujifilm

namespace fujifilm {
using namespace makernote::fujifilm;

std::optional<ParseError> read_raf(Reader &r, ExifData &data)
{
  // The header: big-endian offsets and lengths of the blocks.
  constexpr uint32_t RAF_HEADER_JPEG = 0x54;
  constexpr uint32_t RAF_HEADER_DIRECTORY = 0x5c;
  constexpr uint32_t RAF_HEADER_FUJI_IFD = 0x64;
  // The JPEG's first segment is its APP1: SOI, APP1, length, "Exif\0\0", then the TIFF structure.
  constexpr uint32_t JPEG_TO_TIFF = 2 + 2 + 2 + 6;
  ASSERT_OR_PARSE_ERROR(r.file_length >= RAF_HEADER_FUJI_IFD + 8, CORRUPT_DATA, "RAF header too short", nullptr);
  r.byte_order = std::endian::big;

  const uint32_t jpeg = load_u32_be(r.data + RAF_HEADER_JPEG);
  ASSERT_OR_PARSE_ERROR(uint64_t(jpeg) + JPEG_TO_TIFF + 8 <= r.file_length, CORRUPT_DATA, "RAF JPEG out of bounds", nullptr);
  DEBUG_PRINT("Fujifilm JPEG at %x", jpeg);
  {
    Reader tiff_reader{r.warnings};
    tiff_reader.data = r.data + jpeg + JPEG_TO_TIFF;
    tiff_reader.file_length = r.file_length - jpeg - JPEG_TO_TIFF;
    RETURN_IF_OPT_ERROR(read_exif(tiff_reader, data, nullptr, nullptr));
  }

  FujifilmMakernote &mn = get_makernote(data);

  const uint32_t dir = load_u32_be(r.data + RAF_HEADER_DIRECTORY), dir_length = load_u32_be(r.data + RAF_HEADER_DIRECTORY + 4);
  if (dir) {
    if (auto error = parse_raf_directory(r, data, mn, dir, dir_length)) {
      LOG_WARNING(r, error->message, error->what);
    }
  }

  const uint32_t ifd = load_u32_be(r.data + RAF_HEADER_FUJI_IFD);
  if (ifd && uint64_t(ifd) + 8 <= r.file_length) {
    Reader fr(r.warnings);
    fr.data = r.data + ifd;
    fr.file_length = r.file_length - ifd;
    fr.exif_data = &data;
    // A TIFF structure on the newer bodies (offsets relative to its start); the raw data on the older ones.
    const bool little = std::memcmp(fr.data, "II*\0", 4) == 0, big = std::memcmp(fr.data, "MM\0*", 4) == 0;
    if (little || big) {
      fr.byte_order = little ? std::endian::little : std::endian::big;
      RETURN_IF_OPT_ERROR(fr.seek(4));
      if (auto error = parse_fuji_ifd(fr, data, mn, fr.read_u32(), 0)) {
        LOG_WARNING(r, error->message, error->what);
      }
    }
  }

  if (mn.wb_grb_levels && !data.as_shot_neutral) {
    const auto &l = mn.wb_grb_levels.value;
    data.as_shot_neutral = neutral_from_levels(l[1], l[0], 1, l[2], mn.wb_grb_levels.parsed_from);
  } else if (mn.wb_grgb_levels && !data.as_shot_neutral) {
    const auto &l = mn.wb_grgb_levels.value;
    data.as_shot_neutral = neutral_from_levels(l[1], uint32_t(l[0]) + l[2], 2, l[3], mn.wb_grgb_levels.parsed_from);
  }
  if (mn.wb_grb_levels_auto && !data.auto_neutral) {
    const auto &l = mn.wb_grb_levels_auto.value;
    data.auto_neutral = neutral_from_levels(l[1], l[0], 1, l[2], mn.wb_grb_levels_auto.parsed_from);
  } else if (mn.wb_grgb_levels_auto && !data.auto_neutral) {
    const auto &l = mn.wb_grgb_levels_auto.value;
    data.auto_neutral = neutral_from_levels(l[1], uint32_t(l[0]) + l[2], 2, l[3], mn.wb_grgb_levels_auto.parsed_from);
  }

  build_lens_correction(data, mn);
  return std::nullopt;
}

}  // namespace fujifilm

}  // namespace nexif
