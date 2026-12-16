#include "neonexif/neonexif.hpp"
#include "neonexif/tiff.hpp"
#include "sub_ifds.hpp"

#include <cmath>

// Panasonic writes its raw-specific data as tags of IFD0 of the RW2 (numbered
// from 0x01, clashing with some standard tags), plus a CameraIFD (0x120): a
// little TIFF of its own, with offsets relative to its start. The EXIF and the
// MakerNote proper sit in the embedded JPEG (0x2e).

namespace nexif {

namespace makernote::panasonic {

namespace {

// clang-format off
constexpr uint16_t tag_sensor_top_border    = 0x0004;
constexpr uint16_t tag_sensor_left_border   = 0x0005;
constexpr uint16_t tag_sensor_bottom_border = 0x0006;
constexpr uint16_t tag_sensor_right_border  = 0x0007;
constexpr uint16_t tag_wb_red_level         = 0x0024;
constexpr uint16_t tag_wb_green_level       = 0x0025;
constexpr uint16_t tag_wb_blue_level        = 0x0026;
constexpr uint16_t tag_wb_info2             = 0x0027;
constexpr uint16_t tag_distortion_info      = 0x0119;
constexpr uint16_t tag_camera_ifd           = 0x0120;
// In the CameraIFD.
constexpr uint16_t tag_wb_red_level_auto    = 0x3420;
constexpr uint16_t tag_wb_blue_level_auto   = 0x3421;
// clang-format on

/// The value of a SHORT entry with one value; false (and a warning) otherwise.
bool read_short(Reader &r, const tiff::ifd_entry &entry, uint16_t *out)
{
  if (entry.type != tiff::DType::SHORT || entry.count != 1) {
    LOG_WARNING(r, "Panasonic: unexpected type or count", nullptr);
    return false;
  }
  auto v = tiff::fetch_entry_value<uint16_t>(entry, 0, r);
  if (!v) {
    LOG_WARNING(r, v.error().message, v.error().what);
    return false;
  }
  *out = v.value();
  return true;
}

/// The 16-bit word `i` of an UNDEFINED entry's data.
uint16_t word(Reader &r, const tiff::ifd_entry &entry, int i)
{
  auto v = tiff::fetch_entry_value_raw_offset<uint16_t>(entry, 2 * i, r);
  return v ? v.value() : 0;
}

/// ExifTool's DistortionInfo checksum: over `num` bytes from `start`, `inc` apart.
uint32_t distortion_checksum(const uint8_t *p, int start, int num, int inc)
{
  uint32_t sum = 0;
  for (int i = 0; i < num; ++i) {
    sum = (73 * sum + p[start + i * inc]) % 0xffef;
  }
  return sum;
}

void parse_camera_ifd(Reader &r, PanasonicMakernote &mn, uint32_t offset, uint32_t length)
{
  if (uint64_t(offset) + length > r.file_length || length < 8) {
    LOG_WARNING(r, "Panasonic CameraIFD out of bounds", nullptr);
    return;
  }
  Reader cr(r.warnings);
  cr.data = r.data + offset;
  cr.file_length = length;
  cr.exif_data = r.exif_data;
  cr.file_type = r.file_type;
  cr.file_type_variant = r.file_type_variant;
  if (cr.data[0] == 'I' && cr.data[1] == 'I') {
    cr.byte_order = std::endian::little;
  } else if (cr.data[0] == 'M' && cr.data[1] == 'M') {
    cr.byte_order = std::endian::big;
  } else {
    LOG_WARNING(r, "Panasonic CameraIFD without a TIFF header", nullptr);
    return;
  }
  cr.ptr = 4;
  const uint32_t ifd = cr.read_u32();
  if (uint64_t(ifd) + 2 > length) {
    LOG_WARNING(r, "Panasonic CameraIFD out of bounds", nullptr);
    return;
  }
  cr.ptr = int(ifd);
  const uint16_t num_entries = cr.read_u16();
  if (uint64_t(ifd) + 2 + uint64_t(num_entries) * tiff::ifd_entry::BINARY_SIZE > length) {
    LOG_WARNING(r, "Panasonic CameraIFD out of bounds", nullptr);
    return;
  }
  DEBUG_PRINT("Panasonic CameraIFD: %d entries", num_entries);
  // Read by hand: the entries use types of their own (0x101, 0x102).
  for (int i = 0; i < num_entries; ++i) {
    cr.ptr = int(ifd) + 2 + i * tiff::ifd_entry::BINARY_SIZE;
    const uint16_t tag = cr.read_u16();
    const uint16_t type = cr.read_u16();
    const uint32_t count = cr.read_u32();
    if (tag != tag_wb_red_level_auto && tag != tag_wb_blue_level_auto) {
      continue;
    }
    if (type != uint16_t(tiff::DType::SHORT) || count != 1) {
      LOG_WARNING(r, "Panasonic CameraIFD: unexpected type or count", nullptr);
      continue;
    }
    Tag<uint16_t> &dst = tag == tag_wb_red_level_auto ? mn.wb_red_level_auto : mn.wb_blue_level_auto;
    dst = cr.read_u16();
    dst.parsed_from = tag;
  }
}

/// A white balance as multipliers per channel, turned into a neutral: green
/// over the channel, so green is 1.
Tag<vla<rational64u, 4>> neutral_from_levels(uint32_t r, uint32_t g, uint32_t b, uint16_t parsed_from)
{
  Tag<vla<rational64u, 4>> t;
  if (r == 0 || g == 0 || b == 0) {
    return t;
  }
  t.value.push_back({g, r});
  t.value.push_back({1, 1});
  t.value.push_back({g, b});
  t.is_set = true;
  t.parsed_from = parsed_from;
  return t;
}

/// Solves the tridiagonal system (sub, diag, super) x = rhs in place (rhs becomes x).
void solve_tridiagonal(int n, double *sub, double *diag, double *super, double *rhs)
{
  for (int i = 1; i < n; ++i) {
    const double m = sub[i] / diag[i - 1];
    diag[i] -= m * super[i - 1];
    rhs[i] -= m * rhs[i - 1];
  }
  rhs[n - 1] /= diag[n - 1];
  for (int i = n - 2; i >= 0; --i) {
    rhs[i] = (rhs[i] - super[i] * rhs[i + 1]) / diag[i];
  }
}

/// Panasonic's distortion model, as darktable reads it (with ExifTool's
/// names): an undistorted radius Ru shows the image at radius Rd, with
/// Ru = Rd (1 + s (a Rd^2 + b Rd^4 + c Rd^6)), both normalized to `norm`
/// pixels. Sampled into `lc` as Rd / Ru over Ru in [0, r_max]: the knots are
/// spread by the curvature (in pixels) and their values fit to the curve in
/// the minimax sense, as 16 linear pieces can't pass through it exactly.
void sample_distortion(RadialLensCorrection &lc, double a, double b, double c, double s, double r_max)
{
  constexpr int num_samples = 1024;
  double r[num_samples], g[num_samples];
  // Invert Ru(Rd) with Newton's method, from the previous sample's solution.
  double rd = 0;
  for (int i = 0; i < num_samples; ++i) {
    r[i] = r_max * double(i) / double(num_samples - 1);
    for (int it = 0; it < 8; ++it) {
      const double rd2 = rd * rd;
      const double f = 1 + s * rd2 * (a + rd2 * (b + rd2 * c));
      const double df = 1 + s * rd2 * (3 * a + rd2 * (5 * b + rd2 * 7 * c));
      if (df <= 0) {
        break;  // Past the curve's fold: keep the last good radius.
      }
      rd -= (rd * f - r[i]) / df;
    }
    g[i] = i == 0 ? 1.0 : rd / r[i];  // 1: the limit at the centre.
  }

  // Knots: equal shares of sqrt(|g''| r), the density that spreads the
  // interpolation error in pixels evenly; a floor keeps flat stretches covered.
  const int n = RadialLensCorrection::max_knots;
  double density[num_samples];
  double max_density = 0;
  const double h = r[1] - r[0];
  for (int i = 0; i < num_samples; ++i) {
    const int j = std::min(std::max(i, 1), num_samples - 2);
    const double g2 = std::fabs(g[j - 1] - 2 * g[j] + g[j + 1]) / (h * h);
    density[i] = std::sqrt(g2 * std::max(r[i], 1e-3 * r_max));
    max_density = std::max(max_density, density[i]);
  }
  double cumulative[num_samples];
  cumulative[0] = 0;
  for (int i = 1; i < num_samples; ++i) {
    const double floor = 1e-3 * max_density + 1e-9;
    cumulative[i] = cumulative[i - 1] + 0.5 * (density[i - 1] + density[i] + 2 * floor) * h;
  }
  lc.num_knots = n;
  lc.radius[0] = 0;
  lc.radius[n - 1] = float(r_max);
  for (int k = 1, i = 1; k < n - 1; ++k) {
    const double target = cumulative[num_samples - 1] * double(k) / double(n - 1);
    while (i < num_samples - 1 && cumulative[i] < target) {
      ++i;
    }
    const double t = (target - cumulative[i - 1]) / (cumulative[i] - cumulative[i - 1]);
    lc.radius[k] = float(r[i - 1] + t * h);
  }

  // Lawson's iteration: least squares with weights that grow where the error
  // (in pixels: times r) is largest converges to the minimax fit.
  double weight[num_samples];
  for (int i = 0; i < num_samples; ++i) {
    weight[i] = 1;
  }
  for (int iteration = 0; iteration < 24; ++iteration) {
    double sub[n] = {}, diag[n] = {}, super[n] = {}, rhs[n] = {};
    for (int i = 0, k = 0; i < num_samples; ++i) {
      while (k < n - 2 && r[i] > lc.radius[k + 1]) {
        ++k;
      }
      const double t = (r[i] - lc.radius[k]) / (lc.radius[k + 1] - lc.radius[k]);
      const double w = weight[i] * r[i] * r[i];
      diag[k] += w * (1 - t) * (1 - t);
      diag[k + 1] += w * t * t;
      super[k] += w * (1 - t) * t;
      sub[k + 1] += w * (1 - t) * t;
      rhs[k] += w * (1 - t) * g[i];
      rhs[k + 1] += w * t * g[i];
    }
    diag[0] += 1e-6;  // r = 0 has no weight: pin the centre value softly.
    rhs[0] += 1e-6 * g[0];
    solve_tridiagonal(n, sub, diag, super, rhs);
    for (int k = 0; k < n; ++k) {
      lc.distortion[k] = float(rhs[k]);
    }
    double sum = 0;
    for (int i = 0, k = 0; i < num_samples; ++i) {
      while (k < n - 2 && r[i] > lc.radius[k + 1]) {
        ++k;
      }
      const double t = (r[i] - lc.radius[k]) / (lc.radius[k + 1] - lc.radius[k]);
      const double e = std::fabs((rhs[k] + t * (rhs[k + 1] - rhs[k]) - g[i]) * r[i]);
      weight[i] *= e + 1e-12;
      sum += weight[i];
    }
    for (int i = 0; i < num_samples; ++i) {
      weight[i] = weight[i] / sum * double(num_samples);
    }
  }
}

}  // namespace

ParseResult<bool> parse_rw2_ifd0_entry(Reader &r, ExifData &data, const tiff::ifd_entry &entry)
{
  switch (entry.tag) {
    case tag_sensor_top_border:
    case tag_sensor_left_border:
    case tag_sensor_bottom_border:
    case tag_sensor_right_border:
    case tag_wb_red_level:
    case tag_wb_green_level:
    case tag_wb_blue_level:
    case tag_wb_info2:
    case tag_distortion_info:
    case tag_camera_ifd: break;
    default: return false;
  }
  PanasonicMakernote *mn = std::get_if<PanasonicMakernote>(&data.makernote);
  if (!mn) {
    mn = &data.makernote.emplace<PanasonicMakernote>();
  }

  uint16_t v;
  switch (entry.tag) {
    case tag_sensor_top_border:
    case tag_sensor_left_border:
    case tag_sensor_bottom_border:
    case tag_sensor_right_border:
      if (read_short(r, entry, &v)) {
        mn->sensor_borders.value[entry.tag - tag_sensor_top_border] = v;
        // Set once all four are read (they come in order).
        mn->sensor_borders.is_set = entry.tag == tag_sensor_right_border;
        mn->sensor_borders.parsed_from = tag_sensor_top_border;
      }
      return true;
    case tag_wb_red_level:
    case tag_wb_green_level:
    case tag_wb_blue_level:
      if (read_short(r, entry, &v)) {
        mn->wb_levels.value[entry.tag - tag_wb_red_level] = v;
        mn->wb_levels.is_set = entry.tag == tag_wb_blue_level;
        mn->wb_levels.parsed_from = tag_wb_red_level;
      }
      return true;
    case tag_wb_info2: {
      // A count, then per preset: its EXIF LightSource and its R, G, B levels.
      const uint32_t num = entry.type == tiff::DType::UNDEFINED && entry.count >= 2 ? word(r, entry, 0) : 0;
      if (num > mn->wb_presets.value.values.size() || entry.count < 2 + num * 8) {
        LOG_WARNING(r, "Panasonic WBInfo2 of unexpected size", nullptr);
        return true;
      }
      mn->wb_presets.value.num = 0;
      for (uint32_t i = 0; i < num; ++i) {
        mn->wb_presets.value.push_back({word(r, entry, 1 + 4 * i), word(r, entry, 2 + 4 * i), word(r, entry, 3 + 4 * i), word(r, entry, 4 + 4 * i)});
      }
      mn->wb_presets.is_set = num > 0;
      mn->wb_presets.parsed_from = entry.tag;
      return true;
    }
    case tag_distortion_info: {
      if (entry.type != tiff::DType::UNDEFINED || entry.count != 32) {
        LOG_WARNING(r, "Panasonic DistortionInfo of unexpected size", nullptr);
        return true;
      }
      auto bytes = entry.data_view(r);
      if (!bytes) {
        LOG_WARNING(r, bytes.error().message, bytes.error().what);
        return true;
      }
      const uint8_t *p = (const uint8_t *)bytes.value().data();
      for (int i = 0; i < 16; ++i) {
        mn->distortion_info.value[i] = int16_t(word(r, entry, i));
      }
      // Four checksums, in words 0, 1, 14 and 15 (ExifTool).
      const auto &d = mn->distortion_info.value;
      const uint32_t mismatch = (distortion_checksum(p, 4, 12, 1) ^ uint16_t(d[1])) | (distortion_checksum(p, 16, 12, 1) ^ uint16_t(d[14])) |
                                (distortion_checksum(p, 2, 14, 2) ^ uint16_t(d[0])) | (distortion_checksum(p, 3, 14, 2) ^ uint16_t(d[15]));
      if (mismatch) {
        LOG_WARNING(r, "Panasonic DistortionInfo checksum mismatch: ignored", nullptr);
        return true;
      }
      mn->distortion_info.is_set = true;
      mn->distortion_info.parsed_from = entry.tag;
      return true;
    }
    case tag_camera_ifd:
      if (entry.type == tiff::DType::UNDEFINED && entry.count > 4) {
        parse_camera_ifd(r, *mn, entry.offset(r), entry.count);
      }
      return true;
  }
  return false;
}

void finish(ExifData &data)
{
  const PanasonicMakernote *mn = std::get_if<PanasonicMakernote>(&data.makernote);
  if (!mn) {
    return;
  }

  if (mn->wb_levels && !data.as_shot_neutral) {
    const auto &l = mn->wb_levels.value;
    data.as_shot_neutral = neutral_from_levels(l[0], l[1], l[2], mn->wb_levels.parsed_from);
  }
  if (mn->wb_red_level_auto && mn->wb_blue_level_auto && !data.auto_neutral) {
    constexpr uint32_t green = 1024;
    data.auto_neutral = neutral_from_levels(mn->wb_red_level_auto.value, green, mn->wb_blue_level_auto.value, mn->wb_red_level_auto.parsed_from);
  }

  // The presets, by their EXIF LightSource (as LibRaw indexes them). The
  // camera's Daylight and Cloudy presets match Fine weather (9) and Cloudy (10).
  WhiteBalancePresets &presets = data.white_balance_presets;
  for (uint32_t i = 0; i < mn->wb_presets.value.num; ++i) {
    const auto &p = mn->wb_presets.value.values[i];
    Tag<vla<rational64u, 4>> neutral = neutral_from_levels(p[1], p[2], p[3], mn->wb_presets.parsed_from);
    Tag<vla<rational64u, 4>> *preset = nullptr;
    uint16_t kelvin = 0;
    // clang-format off
    switch (p[0]) {
      case 1:  // Daylight
      case 9:  preset = &presets.daylight; break;  // Fine weather
      case 10: preset = &presets.cloudy; break;
      case 11: preset = &presets.shade; break;
      case 3:  preset = &presets.tungsten; break;
      case 4:  preset = &presets.flash; break;
      case 12: preset = &presets.fluorescent_daylight; break;
      case 13: preset = &presets.fluorescent_day_white; break;
      case 14: preset = &presets.fluorescent_cool_white; break;
      case 15: preset = &presets.fluorescent_white; break;
      case 16: preset = &presets.fluorescent_warm_white; break;
      case 17: kelvin = 2856; break;  // Standard light A
      case 18: kelvin = 4874; break;  // Standard light B
      case 19: kelvin = 6774; break;  // Standard light C
      case 20: kelvin = 5500; break;  // D55
      case 21: kelvin = 6500; break;  // D65
      case 22: kelvin = 7500; break;  // D75
      case 23: kelvin = 5000; break;  // D50
      case 24: kelvin = 3200; break;  // ISO studio tungsten
    }
    // clang-format on
    if (preset && !preset->is_set) {
      *preset = neutral;
    } else if (kelvin && neutral.is_set && presets.kelvin.num < presets.kelvin.values.size()) {
      presets.kelvin.push_back({kelvin, neutral.value});
    }
  }

  // The distortion, when the camera has it on (the low nibble of word 7).
  // DistortionInfo words: 4 = b, 5 = the scale s, 8 = a, 11 = c (all / 2^15),
  // 12 = the radius, in raw pixels, that the polynomial's radius 1 is: the
  // half diagonal of the sensor's native-aspect frame (so beyond the corners
  // of a 3:2 or 16:9 crop of a 4:3 sensor).
  const auto &d = mn->distortion_info.value;
  if (mn->distortion_info && (d[7] & 0xf) == 1 && d[12] > 0 && mn->sensor_borders) {
    constexpr float one = float(1 << 15);
    const auto &sb = mn->sensor_borders.value;  // top, left, bottom, right
    const float width = float(sb[3]) - float(sb[1]);
    const float height = float(sb[2]) - float(sb[0]);
    const float norm = float(d[12]);
    const float half_diagonal = 0.5f * std::sqrt(width * width + height * height);
    if (width > 0 && height > 0 && float(d[5]) > -one) {
      RadialLensCorrection lc;
      // The image's rectangle, scaled about its centre to a half diagonal of `norm`.
      const float scale = norm / half_diagonal;
      lc.ref_width = width * scale;
      lc.ref_height = height * scale;
      lc.ref_x = float(sb[1]) + 0.5f * (width - lc.ref_width);
      lc.ref_y = float(sb[0]) + 0.5f * (height - lc.ref_height);
      lc.has_distortion = true;
      sample_distortion(lc, float(d[8]) / one, float(d[4]) / one, float(d[11]) / one, 1 / (1 + float(d[5]) / one), half_diagonal / norm);
      data.lens_correction = lc;
      data.lens_correction.parsed_from = mn->distortion_info.parsed_from;
    }
  }
}

}  // namespace makernote::panasonic

}  // namespace nexif
