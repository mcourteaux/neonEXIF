#include "neonexif/neonexif.hpp"
#include "neonexif/tiff.hpp"
#include "neonexif/tag_helpers.hpp"
#include "sub_ifds.hpp"

#include <algorithm>
#include <cmath>

// Olympus (and OM System) MakerNotes come in three headers:
//  - "OLYMP\0" + 2 bytes: the old style; the IFD follows, its offsets are
//    relative to the TIFF header, as are those in its sub-IFDs.
//  - "OLYMPUS\0" + "II"/"MM" + 2 bytes: offsets relative to the MakerNote.
//  - "OM SYSTEM\0" + 2 bytes + "II"/"MM" + 2 bytes: the same, four bytes later.
// The main IFD points to sub-IFDs (Equipment 0x2010, CameraSettings 0x2020,
// ImageProcessing 0x2040, RawInfo 0x3000, ...): an IFD (or LONG) offset in the
// new style, an UNDEFINED blob holding the IFD in the old style. In both cases
// the entry's offset is where the sub-IFD starts.

// clang-format off

constexpr static uint16_t IFD_OLYMPUS = 0x100;
constexpr static uint16_t IFD_OLYMPUS_IMAGE_PROCESSING = 0x200;
constexpr static uint16_t IFD_OLYMPUS_RAW_INFO = 0x400;

#define NEXIF_ALL_OLYMPUS_TAGS(x)                                                                                 \
x(0x1017, IFD_OLYMPUS                 , SHORT    , uint16_t, red_balance                    , count_limvar<2> )  \
x(0x1018, IFD_OLYMPUS                 , SHORT    , uint16_t, blue_balance                   , count_limvar<2> )  \
x(0x2040, IFD_OLYMPUS                 , UNDEFINED, uint8_t , image_processing               , count_var       )  \
x(0x3000, IFD_OLYMPUS                 , UNDEFINED, uint8_t , raw_info                       , count_var       )  \
x(0x0100, IFD_OLYMPUS_IMAGE_PROCESSING, SHORT    , uint16_t, wb_rb_levels                   , count_limvar<4> )  \
x(0x0101, IFD_OLYMPUS_IMAGE_PROCESSING, SHORT    , uint16_t, wb_rb_levels_auto              , count_limvar<4> )  \
x(0x0102, IFD_OLYMPUS_IMAGE_PROCESSING, SHORT    , uint16_t, wb_rb_levels_3000k             , count_limvar<4> )  \
x(0x010d, IFD_OLYMPUS_IMAGE_PROCESSING, SHORT    , uint16_t, wb_rb_levels_7500k             , count_limvar<4> )  \
x(0x010e, IFD_OLYMPUS_IMAGE_PROCESSING, SHORT    , uint16_t, wb_rb_levels_cwb1              , count_limvar<4> )  \
x(0x0111, IFD_OLYMPUS_IMAGE_PROCESSING, SHORT    , uint16_t, wb_rb_levels_cwb4              , count_limvar<4> )  \
x(0x0121, IFD_OLYMPUS_IMAGE_PROCESSING, SHORT    , uint16_t, wb_rb_levels_flash             , count_limvar<4> )  \
x(0x0612, IFD_OLYMPUS_IMAGE_PROCESSING | IFD_OLYMPUS_RAW_INFO, SHORT, uint16_t, crop_left   , count_limvar<2> )  \
x(0x0613, IFD_OLYMPUS_IMAGE_PROCESSING | IFD_OLYMPUS_RAW_INFO, SHORT, uint16_t, crop_top    , count_limvar<2> )  \
x(0x0614, IFD_OLYMPUS_IMAGE_PROCESSING | IFD_OLYMPUS_RAW_INFO, LONG , uint32_t, crop_width  , count_scalar    )  \
x(0x0615, IFD_OLYMPUS_IMAGE_PROCESSING | IFD_OLYMPUS_RAW_INFO, LONG , uint32_t, crop_height , count_scalar    )  \
x(0x150a, IFD_OLYMPUS_IMAGE_PROCESSING, FLOAT    , float   , distortion_params              , count_fixed<4>  )  \
x(0x150c, IFD_OLYMPUS_IMAGE_PROCESSING, FLOAT    , float   , chromatic_aberration_params    , count_fixed<6>  )  \
x(0x0100, IFD_OLYMPUS_RAW_INFO        , SHORT    , uint16_t, wb_rb_levels_used              , count_fixed<2>  )  \
x(0x0110, IFD_OLYMPUS_RAW_INFO        , SHORT    , uint16_t, wb_rb_levels_auto_             , count_fixed<2>  )  \
x(0x0120, IFD_OLYMPUS_RAW_INFO        , SHORT    , uint16_t, wb_rb_levels_shade             , count_fixed<2>  )  \
x(0x0121, IFD_OLYMPUS_RAW_INFO        , SHORT    , uint16_t, wb_rb_levels_cloudy            , count_fixed<2>  )  \
x(0x0122, IFD_OLYMPUS_RAW_INFO        , SHORT    , uint16_t, wb_rb_levels_fine_weather      , count_fixed<2>  )  \
x(0x0123, IFD_OLYMPUS_RAW_INFO        , SHORT    , uint16_t, wb_rb_levels_tungsten          , count_fixed<2>  )  \
x(0x0124, IFD_OLYMPUS_RAW_INFO        , SHORT    , uint16_t, wb_rb_levels_evening_sunlight  , count_fixed<2>  )  \
x(0x0130, IFD_OLYMPUS_RAW_INFO        , SHORT    , uint16_t, wb_rb_levels_daylight_fluor    , count_fixed<2>  )  \
x(0x0131, IFD_OLYMPUS_RAW_INFO        , SHORT    , uint16_t, wb_rb_levels_day_white_fluor   , count_fixed<2>  )  \
x(0x0132, IFD_OLYMPUS_RAW_INFO        , SHORT    , uint16_t, wb_rb_levels_cool_white_fluor  , count_fixed<2>  )  \
x(0x0133, IFD_OLYMPUS_RAW_INFO        , SHORT    , uint16_t, wb_rb_levels_white_fluorescent , count_fixed<2>  )

// clang-format on

namespace nexif {

namespace makernote::olympus {

namespace {

NEXIF_MAKE_TO_STRING(NEXIF_ALL_OLYMPUS_TAGS);

/// The colour temperatures of ImageProcessing's presets 0x0102 .. 0x010d.
constexpr uint16_t preset_kelvin[12] = {3000, 3300, 3600, 3900, 4000, 4300, 4500, 4800, 5300, 6000, 6600, 7500};

/// The first two values (red, blue) of a SHORT entry of 2 or 4 (R, B, G, G).
ParseResult<bool> read_rb(Reader &r, const tiff::ifd_entry &entry, uint16_t ifd, Tag<std::array<uint16_t, 2>> &dst)
{
  if (entry.type != tiff::DType::SHORT || entry.count < 2) {
    LOG_WARNING(r, "Unexpected type or count", to_str(entry.tag, ifd));
    return false;
  }
  DECL_OR_RETURN(uint16_t, red, tiff::fetch_entry_value<uint16_t>(entry, 0, r));
  DECL_OR_RETURN(uint16_t, blue, tiff::fetch_entry_value<uint16_t>(entry, 1, r));
  dst = std::array<uint16_t, 2>{red, blue};
  dst.parsed_from = entry.tag;
  return true;
}

ParseResult<uint32_t> read_uint(Reader &r, const tiff::ifd_entry &entry)
{
  if (entry.type == tiff::DType::SHORT) {
    DECL_OR_RETURN(uint16_t, v, tiff::fetch_entry_value<uint16_t>(entry, 0, r));
    return uint32_t(v);
  }
  if (entry.type == tiff::DType::LONG) {
    return tiff::fetch_entry_value<uint32_t>(entry, 0, r);
  }
  return PARSE_ERROR(CORRUPT_DATA, "Unexpected type", nullptr);
}

/// `n` FLOAT values; false when the entry holds something else.
ParseResult<bool> read_floats(Reader &r, const tiff::ifd_entry &entry, float *out, uint32_t n)
{
  if (entry.type != tiff::DType::FLOAT || entry.count != n) {
    LOG_WARNING(r, "Unexpected type or count", to_str(entry.tag, IFD_OLYMPUS_IMAGE_PROCESSING));
    return false;
  }
  for (uint32_t i = 0; i < n; ++i) {
    DECL_OR_RETURN(float, v, tiff::fetch_entry_value<float>(entry, i, r));
    out[i] = v;
  }
  return true;
}

/// Red and blue levels (times 256, green 256) as a neutral.
Tag<vla<rational64u, 4>> neutral_from_rb(const Tag<std::array<uint16_t, 2>> &l)
{
  Tag<vla<rational64u, 4>> t;
  if (!l || l.value[0] == 0 || l.value[1] == 0) {
    return t;
  }
  t.value.push_back({256, l.value[0]});
  t.value.push_back({1, 1});
  t.value.push_back({256, l.value[1]});
  t.is_set = true;
  t.parsed_from = l.parsed_from;
  return t;
}

/// Calls `fn(entry)` for every entry of the IFD at `offset`.
template <typename Fn>
std::optional<ParseError> walk_ifd(Reader &r, uint32_t offset, uint16_t ifd, Fn &&fn)
{
  RETURN_IF_OPT_ERROR(r.seek(offset));
  ASSERT_OR_PARSE_ERROR(uint64_t(offset) + 2 <= r.file_length, CORRUPT_DATA, "Olympus IFD out of bounds", nullptr);
  const uint16_t num_entries = r.read_u16();
  ASSERT_OR_PARSE_ERROR(uint64_t(offset) + 2 + uint64_t(num_entries) * tiff::ifd_entry::BINARY_SIZE <= r.file_length, CORRUPT_DATA,
                        "Olympus IFD out of bounds", nullptr);
  DEBUG_PRINT("Olympus IFD 0x%x at %u: %d entries", ifd, offset, num_entries);
  Indenter indenter;
  for (int i = 0; i < num_entries; ++i) {
    r.ptr = int(offset + 2 + i * tiff::ifd_entry::BINARY_SIZE);
    const tiff::ifd_entry entry = tiff::read_ifd_entry(r);
    debug_print_ifd_entry(r, entry, to_str(entry.tag, ifd));
    if (auto result = fn(entry); !result) {
      LOG_WARNING(r, result.error().message, to_str(entry.tag, ifd));
    }
  }
  return std::nullopt;
}

std::optional<ParseError> parse_image_processing(Reader &r, OlympusMakernote &mn, uint32_t offset)
{
  return walk_ifd(r, offset, IFD_OLYMPUS_IMAGE_PROCESSING, [&](const tiff::ifd_entry &entry) -> ParseResult<bool> {
    constexpr uint16_t ifd = IFD_OLYMPUS_IMAGE_PROCESSING;
    const uint16_t tag = entry.tag;
    if (tag == 0x0100) {
      return read_rb(r, entry, ifd, mn.wb_rb_levels);
    }
    if (tag == 0x0101) {
      // The camera's auto white balance; all 0 or all 256 when it has none.
      Tag<std::array<uint16_t, 2>> l;
      DECL_OR_RETURN(bool, ok, read_rb(r, entry, ifd, l));
      if (ok && l.value[0] != 0 && !(l.value[0] == 256 && l.value[1] == 256)) {
        mn.wb_rb_levels_auto = l;
      }
      return ok;
    }
    if (tag >= 0x0102 && tag <= 0x010d) {
      return read_rb(r, entry, ifd, mn.wb_rb_levels_kelvin[tag - 0x0102]);
    }
    if (tag >= 0x010e && tag <= 0x0111) {
      return read_rb(r, entry, ifd, mn.wb_rb_levels_custom[tag - 0x010e]);
    }
    if (tag == 0x0121) {
      return read_rb(r, entry, ifd, mn.wb_rb_levels_flash);
    }
    if (tag >= 0x0612 && tag <= 0x0615) {
      DECL_OR_RETURN(uint32_t, v, read_uint(r, entry));
      mn.crop.value[tag - 0x0612] = v;
      mn.crop.is_set |= tag == 0x0615;
      mn.crop.parsed_from = 0x0612;
      return true;
    }
    if (tag == 0x150a) {
      DECL_OR_RETURN(bool, ok, read_floats(r, entry, mn.distortion_params.value.data(), 4));
      mn.distortion_params.is_set = ok;
      mn.distortion_params.parsed_from = tag;
      return ok;
    }
    if (tag == 0x150c) {
      DECL_OR_RETURN(bool, ok, read_floats(r, entry, mn.chromatic_aberration_params.value.data(), 6));
      mn.chromatic_aberration_params.is_set = ok;
      mn.chromatic_aberration_params.parsed_from = tag;
      return ok;
    }
    return false;
  });
}

/// RawInfo (older compacts): the as-shot and auto white balance and the named presets.
std::optional<ParseError> parse_raw_info(Reader &r, OlympusMakernote &mn, ExifData &data, uint32_t offset)
{
  WhiteBalancePresets &presets = data.white_balance_presets;
  return walk_ifd(r, offset, IFD_OLYMPUS_RAW_INFO, [&](const tiff::ifd_entry &entry) -> ParseResult<bool> {
    constexpr uint16_t ifd = IFD_OLYMPUS_RAW_INFO;
    Tag<std::array<uint16_t, 2>> *dst = nullptr;
    Tag<vla<rational64u, 4>> *preset = nullptr;
    Tag<std::array<uint16_t, 2>> l;
    // clang-format off
    switch (entry.tag) {
      case 0x0100: dst = &mn.wb_rb_levels; break;
      case 0x0110: dst = &mn.wb_rb_levels_auto; break;
      case 0x0120: preset = &presets.shade; break;
      case 0x0121: preset = &presets.cloudy; break;
      case 0x0122: preset = &presets.daylight; break;      // Fine weather.
      case 0x0123: preset = &presets.tungsten; break;
      case 0x0130: preset = &presets.fluorescent_daylight; break;
      case 0x0131: preset = &presets.fluorescent_day_white; break;
      case 0x0132: preset = &presets.fluorescent_cool_white; break;
      case 0x0133: preset = &presets.fluorescent_white; break;
      // 0x0124, evening sunlight, has no place among the presets.
      case 0x0612: case 0x0613: case 0x0614: case 0x0615: {
        DECL_OR_RETURN(uint32_t, v, read_uint(r, entry));
        mn.crop.value[entry.tag - 0x0612] = v;
        mn.crop.is_set |= entry.tag == 0x0615;
        mn.crop.parsed_from = 0x0612;
        return true;
      }
      default: return false;
    }
    // clang-format on
    DECL_OR_RETURN(bool, ok, read_rb(r, entry, ifd, dst ? *dst : l));
    if (ok && preset && !*preset) {
      *preset = neutral_from_rb(l);
    }
    return ok;
  });
}

/// Knots for a curve f over [0, 1] whose error weighs r |f - linear|:
/// placed where r |f''| is large, and their values the least-squares fit of
/// the piecewise linear curve (half the error of interpolating f at them).
/// `f2` is |f''|.
template <typename F, typename F2>
void fit_knots(RadialLensCorrection &lc, F &&f, F2 &&f2)
{
  constexpr int n = RadialLensCorrection::max_knots;
  constexpr int num_samples = 1024;
  // Equidistribute sqrt(r |f''|) (the interpolation error over a span h goes
  // as h^2 r |f''|), with a floor so flat stretches still get knots.
  double cum[num_samples + 1];
  double density_max = 0;
  for (int i = 0; i <= num_samples; ++i) {
    const double r = double(i) / num_samples;
    density_max = std::max(density_max, r * f2(r));
  }
  cum[0] = 0;
  double prev = std::sqrt(1e-3 * density_max + 1e-12);
  for (int i = 1; i <= num_samples; ++i) {
    const double r = double(i) / num_samples;
    const double cur = std::sqrt(r * f2(r) + 1e-3 * density_max + 1e-12);
    cum[i] = cum[i - 1] + 0.5 * (prev + cur);
    prev = cur;
  }
  double knots[n];
  for (int k = 0, i = 0; k < n; ++k) {
    const double target = cum[num_samples] * k / (n - 1);
    while (i < num_samples - 1 && cum[i + 1] < target) {
      ++i;
    }
    const double t = std::clamp((target - cum[i]) / std::max(cum[i + 1] - cum[i], 1e-300), 0.0, 1.0);
    knots[k] = (i + t) / num_samples;
  }
  knots[0] = 0, knots[n - 1] = 1;

  // Least squares, weighed by r: the normal equations of the hat functions
  // are tridiagonal.
  double diag[n] = {}, off[n] = {}, rhs[n] = {};
  for (int k = 0; k + 1 < n; ++k) {
    constexpr int per_span = 64;
    for (int s = 0; s < per_span; ++s) {
      const double t = (s + 0.5) / per_span;
      const double r = knots[k] + t * (knots[k + 1] - knots[k]);
      const double w = r * r * (knots[k + 1] - knots[k]);
      const double a = 1 - t, b = t, y = f(r);
      diag[k] += w * a * a, diag[k + 1] += w * b * b, off[k] += w * a * b;
      rhs[k] += w * a * y, rhs[k + 1] += w * b * y;
    }
  }
  // Thomas algorithm.
  double c[n], d[n];
  c[0] = off[0] / diag[0], d[0] = rhs[0] / diag[0];
  for (int k = 1; k < n; ++k) {
    const double m = diag[k] - off[k - 1] * c[k - 1];
    c[k] = off[k] / m;
    d[k] = (rhs[k] - off[k - 1] * d[k - 1]) / m;
  }
  double v[n];
  v[n - 1] = d[n - 1];
  for (int k = n - 2; k >= 0; --k) {
    v[k] = d[k] - c[k] * v[k + 1];
  }

  lc.num_knots = n;
  for (int k = 0; k < n; ++k) {
    lc.radius[k] = float(knots[k]);
    lc.distortion[k] = float(v[k]);
  }
}

}  // namespace

std::optional<ParseError> parse_makernote(Reader &r, ExifData &data, uint32_t offset, uint32_t length)
{
  using namespace std::string_view_literals;
  ASSERT_OR_PARSE_ERROR(uint64_t(offset) + 16 <= r.file_length && length >= 16, CORRUPT_DATA, "Olympus MakerNote too short", nullptr);
  const char *p = r.data + offset;

  Reader mr(r.warnings);
  mr.strict_mode = r.strict_mode;
  mr.file_type = r.file_type;
  mr.file_type_variant = r.file_type_variant;
  mr.exif_data = &data;
  uint32_t ifd_offset;
  const char *byte_order;
  if (std::memcmp(p, "OLYMPUS\0"sv.data(), 8) == 0) {
    mr.data = p, mr.file_length = r.file_length - offset;
    byte_order = p + 8, ifd_offset = 12;
  } else if (std::memcmp(p, "OM SYSTEM\0"sv.data(), 10) == 0) {
    mr.data = p, mr.file_length = r.file_length - offset;
    byte_order = p + 12, ifd_offset = 16;
  } else if (std::memcmp(p, "OLYMP\0"sv.data(), 6) == 0) {
    mr.data = r.data, mr.file_length = r.file_length;
    byte_order = nullptr, ifd_offset = offset + 8;
  } else {
    return PARSE_ERROR(UNKNOWN_FILE_TYPE, "Unknown Olympus MakerNote header", nullptr);
  }
  if (!byte_order) {
    mr.byte_order = r.byte_order;
  } else if (byte_order[0] == 'I' && byte_order[1] == 'I') {
    mr.byte_order = std::endian::little;
  } else if (byte_order[0] == 'M' && byte_order[1] == 'M') {
    mr.byte_order = std::endian::big;
  } else {
    return PARSE_ERROR(CORRUPT_DATA, "Olympus MakerNote without byte order", nullptr);
  }

  OlympusMakernote &mn = data.makernote.emplace<OlympusMakernote>();
  uint32_t image_processing = 0, raw_info = 0;
  Tag<uint16_t> red, blue;
  RETURN_IF_OPT_ERROR(walk_ifd(mr, ifd_offset, IFD_OLYMPUS, [&](const tiff::ifd_entry &entry) -> ParseResult<bool> {
    switch (entry.tag) {
      case 0x1017:
      case 0x1018: {
        if (entry.type != tiff::DType::SHORT) {
          return PARSE_ERROR(CORRUPT_DATA, "Unexpected type", nullptr);
        }
        DECL_OR_RETURN(uint16_t, v, tiff::fetch_entry_value<uint16_t>(entry, 0, mr));
        (entry.tag == 0x1017 ? red : blue) = v;
        return true;
      }
      case 0x2040: image_processing = entry.offset(mr); return true;
      case 0x3000: raw_info = entry.offset(mr); return true;
    }
    return false;
  }));
  if (red && blue) {
    mn.red_blue_balance = std::array<uint16_t, 2>{red.value, blue.value};
    mn.red_blue_balance.parsed_from = 0x1017;
  }
  if (image_processing) {
    if (auto error = parse_image_processing(mr, mn, image_processing)) {
      LOG_WARNING(r, error->message, "Olympus ImageProcessing");
    }
  }
  if (raw_info) {
    if (auto error = parse_raw_info(mr, mn, data, raw_info)) {
      LOG_WARNING(r, error->message, "Olympus RawInfo");
    }
  }

  // The white balance.
  const Tag<std::array<uint16_t, 2>> &as_shot = mn.wb_rb_levels ? mn.wb_rb_levels : mn.red_blue_balance;
  if (!data.as_shot_neutral) {
    data.as_shot_neutral = neutral_from_rb(as_shot);
  }
  if (!data.auto_neutral) {
    data.auto_neutral = neutral_from_rb(mn.wb_rb_levels_auto);
  }

  // The presets by colour temperature. Three are fluorescent tubes (they sit
  // off the line of the others, towards green); the rest follow daylight and
  // tungsten. The named presets take those the camera names, and kelvin the
  // others, and every one that isn't a fluorescent tube as well, by its
  // temperature.
  WhiteBalancePresets &presets = data.white_balance_presets;
  const auto named = [&](Tag<vla<rational64u, 4>> &dst, int idx) {
    if (!dst) {
      dst = neutral_from_rb(mn.wb_rb_levels_kelvin[idx]);
    }
  };
  named(presets.tungsten, 0);                // 3000 K
  named(presets.fluorescent_cool_white, 4);  // 4000 K: fluorescent 1, W
  named(presets.fluorescent_day_white, 6);   // 4500 K: fluorescent 2, N
  named(presets.daylight, 8);                // 5300 K: fine weather
  named(presets.cloudy, 9);                  // 6000 K
  named(presets.fluorescent_daylight, 10);   // 6600 K: fluorescent 3, D
  named(presets.shade, 11);                  // 7500 K
  if (!presets.flash) {
    presets.flash = neutral_from_rb(mn.wb_rb_levels_flash);
  }
  for (int idx : {0, 1, 2, 3, 5, 7, 8, 9, 11}) {
    Tag<vla<rational64u, 4>> neutral = neutral_from_rb(mn.wb_rb_levels_kelvin[idx]);
    if (neutral && presets.kelvin.num < presets.kelvin.values.size()) {
      presets.kelvin.push_back({preset_kelvin[idx], neutral.value});
    }
  }
  return std::nullopt;
}

void finish(ExifData &data)
{
  const OlympusMakernote *mn = std::get_if<OlympusMakernote>(&data.makernote);
  if (!mn || data.lens_correction) {
    return;
  }
  const ImageData *raw = data.full_resolution_image(true);
  if (!raw) {
    return;
  }

  // The lens corrections, as darktable reads them (src/iop/lens.cc). The
  // radius r is 1 at the half diagonal of the image shown (the crop); an
  // output pixel at r shows the raw at R = r f(r), f(r) = s (1 + k2 (r s)^2 +
  // k4 (r s)^4 + k6 (r s)^6); red and blue are at R (1 + c0 + c2 R^2 + c4 R^4).
  // A polynomial: sampled into knots. "0 0 0 1" is no correction.
  const auto &dp = mn->distortion_params;
  const auto &cp = mn->chromatic_aberration_params;
  const bool has_distortion = dp && (dp.value[0] != 0 || dp.value[1] != 0 || dp.value[2] != 0) && dp.value[3] > 0;
  bool has_ca = false;
  for (int i = 0; cp && i < 6; ++i) {
    has_ca |= cp.value[i] != 0;
  }
  if (!has_distortion && !has_ca) {
    return;
  }

  RadialLensCorrection lc;
  if (mn->crop && mn->crop.value[2] && mn->crop.value[3]) {
    lc.ref_x = float(mn->crop.value[0]), lc.ref_y = float(mn->crop.value[1]);
    lc.ref_width = float(mn->crop.value[2]), lc.ref_height = float(mn->crop.value[3]);
  } else if (raw->image_width && raw->image_height) {
    lc.ref_width = float(raw->image_width.value), lc.ref_height = float(raw->image_height.value);
  } else {
    return;
  }

  const double k2 = has_distortion ? dp.value[0] : 0, k4 = has_distortion ? dp.value[1] : 0;
  const double k6 = has_distortion ? dp.value[2] : 0, s = has_distortion ? dp.value[3] : 1;
  const auto f = [&](double r) {
    const double rs2 = r * s * r * s;
    return s * (1 + rs2 * (k2 + rs2 * (k4 + rs2 * k6)));
  };
  const auto f2 = [&](double r) {
    const double s2 = s * s, rs2 = r * r * s2;
    return std::abs(s * s2 * (2 * k2 + rs2 * (12 * k4 + rs2 * 30 * k6)));
  };
  fit_knots(lc, f, f2);
  lc.has_distortion = has_distortion;

  if (has_ca) {
    lc.has_chromatic_aberration = true;
    for (uint32_t i = 0; i < lc.num_knots; ++i) {
      const double r = lc.radius[i], R = r * f(r), R2 = R * R;
      lc.ca_red[i] = float(1 + cp.value[0] + R2 * (cp.value[1] + R2 * cp.value[2]));
      lc.ca_blue[i] = float(1 + cp.value[3] + R2 * (cp.value[4] + R2 * cp.value[5]));
    }
  }
  for (uint32_t i = 0; i < lc.num_knots; ++i) {
    DEBUG_PRINT("Olympus lens correction knot %.9g: distortion %.9g, red %.9g, blue %.9g", lc.radius[i], lc.distortion[i], lc.ca_red[i], lc.ca_blue[i]);
  }
  data.lens_correction = lc;
  data.lens_correction.parsed_from = has_distortion ? dp.parsed_from : cp.parsed_from;
}

}  // namespace makernote::olympus

}  // namespace nexif
