#pragma once

#include <cstdint>
#include <string_view>
#include <string>
#include <cstdio>
#include <cstdlib>
#include <list>
#include <variant>
#include <vector>
#include <cassert>
#include <cstring>
#include <array>
#include <bit>

namespace nexif {

inline int __indent = 0;
inline bool enable_debug_print = false;
inline int default_debug_print(const char *v)
{
  return std::printf("\033[2m[NeonEXIF] %s\033[0m\n", v);
}
inline int (*debug_print_fn)(const char *) = default_debug_print;
struct Indenter {
  Indenter() { __indent++; }
  ~Indenter() { __indent--; }
};
#define DEBUG_PRINT(fmt, args...)                                           \
  if (enable_debug_print) {                                                 \
    char _buf[1024];                                                        \
    std::snprintf(_buf, sizeof(_buf), "%*s" fmt, __indent * 4, "", ##args); \
    debug_print_fn(_buf);                                                   \
  }

template <typename T>
inline T byteswap_first_n(T t, int first_n)
{
  if constexpr (std::is_same_v<T, float>) {
    uint32_t v;
    std::memcpy(&v, &t, 4);
    v = byteswap_first_n(v, first_n);
    std::memcpy(&t, &v, 4);
    return t;
  } else if constexpr (std::is_same_v<T, double>) {
    uint64_t v;
    std::memcpy(&v, &t, 8);
    v = byteswap_first_n(v, first_n);
    std::memcpy(&t, &v, 8);
    return t;
  } else {
    static_assert(sizeof(T) <= 8);
    static_assert((sizeof(T) & (sizeof(T) - 1)) == 0);
    if (first_n == 1)
      return t;
    if (first_n == 2)
      return __builtin_bswap16(t);
    if (first_n == 4)
      return __builtin_bswap32(t);
    if (first_n == 8)
      return __builtin_bswap64(t);

    return t;
  }
}

template <typename T>
inline T byteswap(T t)
{
  if constexpr (std::is_same_v<T, float>) {
    uint32_t v;
    std::memcpy(&v, &t, 4);
    v = byteswap(v);
    std::memcpy(&t, &v, 4);
    return t;
  } else if constexpr (std::is_same_v<T, double>) {
    uint64_t v;
    std::memcpy(&v, &t, 8);
    v = byteswap(v);
    std::memcpy(&t, &v, 8);
    return t;
  } else {
#ifdef __cpp_lib_byteswap
    return std::byteswap(t);
#else
    static_assert(sizeof(T) <= 8);
    static_assert((sizeof(T) & (sizeof(T) - 1)) == 0);
    if constexpr (sizeof(T) == 1)
      return t;
    if constexpr (sizeof(T) == 2)
      return __builtin_bswap16(t);
    if constexpr (sizeof(T) == 4)
      return __builtin_bswap32(t);
    if constexpr (sizeof(T) == 8)
      return __builtin_bswap64(t);
#endif
  }
}

struct ParseError {
  enum Code {
    CANNOT_OPEN_FILE,
    UNKNOWN_FILE_TYPE,
    CORRUPT_DATA,
    TAG_NOT_FOUND,
    INTERNAL_ERROR,
  } code;
  const char *message{nullptr};
  const char *what{nullptr};
};

inline const char *to_str(ParseError::Code c)
{
  switch (c) {
    case ParseError::CANNOT_OPEN_FILE: return "Cannot open file";
    case ParseError::UNKNOWN_FILE_TYPE: return "Unknown file type";
    case ParseError::CORRUPT_DATA: return "Corrupt data";
    case ParseError::TAG_NOT_FOUND: return "Tag not found";
    case ParseError::INTERNAL_ERROR: return "Internal error";
  }
  std::abort();
}

struct ParseWarning {
  const char *msg{nullptr};
  const char *what{nullptr};
};

template <typename T>
struct [[nodiscard]] ParseResult {
  std::variant<T, ParseError> _v;
  std::list<ParseWarning> warnings;

  // clang-format off
  ParseResult(T t) : _v(t) {}
  ParseResult(ParseError::Code code, const char *msg) : _v(ParseError(code, msg)) {}
  ParseResult(ParseError err) : _v(err) {}
  // clang-format on

  operator bool() const
  {
    return _v.index() == 0;
  }
  const T &value() const
  {
    return std::get<0>(_v);
  }
  const ParseError &error() const
  {
    return std::get<1>(_v);
  }
};

#define DECL_OR_RETURN(_type, _var, _call) \
  _type _var;                              \
  {                                        \
    if (auto _r = _call) {                 \
      _var = _r.value();                   \
    } else {                               \
      return _r.error();                   \
    }                                      \
  }

#define ASSIGN_OR_RETURN(_var, _call) \
  {                                   \
    if (auto _r = _call) {            \
      _var = _r.value();              \
    } else {                          \
      return _r.error();              \
    }                                 \
  }

enum FileType {
  TIFF,
  CIFF,
  JPEG,
  FUJIFILM_RAF,
  MRW,
  SIGMA_FOVB,
  CANON_CR3
};
enum FileTypeVariant {
  STANDARD,
  TIFF_ORF,
  TIFF_RW2,
};

inline const char *to_str(FileType ft)
{
  switch (ft) {
    case TIFF: return "TIFF";
    case CIFF: return "CIFF";
    case JPEG: return "JPEG";
    case FUJIFILM_RAF: return "RAF";
    case MRW: return "MRW";
    case SIGMA_FOVB: return "FOVb";
    case CANON_CR3: return "CR3";
  }
  std::abort();
}

inline const char *to_str(FileType ft, FileTypeVariant v)
{
  switch (ft) {
    case TIFF:
      switch (v) {
        case STANDARD: return "TIFF";
        case TIFF_ORF: return "TIFF/ORF";
        case TIFF_RW2: return "TIFF/RW2";
        default: std::abort();
      }
    case CIFF:
      switch (v) {
        case STANDARD: return "CIFF";
        default: std::abort();
      }
    case JPEG: return "JPEG";
    case FUJIFILM_RAF: return "RAF";
    case MRW: return "MRW";
    case SIGMA_FOVB: return "FOVb";
    case CANON_CR3: return "CR3";
  }
  std::abort();
}

/** Data struct holding relative to `this` pointer to a const char*, meant for
 * refering to string data stored in a buffer closeby. */
struct CharData {
  CharData() = default;

  CharData(const CharData &o) = delete;
  CharData &operator=(const CharData &o) = delete;

  CharData &operator=(const std::string_view &sv)
  {
    assert(sv.length() <= 0xffff && "string too long");
    set(sv.data(), sv.length());
    return *this;
  }

  explicit CharData(const char *ptr, uint16_t len)
  {
    set(ptr, len);
  }

  explicit CharData(const std::string_view &sv)
  {
    assert(sv.length() <= 0xffff && "string too long");
    set(sv.data(), sv.length());
  }

  int16_t ptr_offset{0};
  uint16_t length{0};

  CharData &set(const char *ptr, uint16_t len)
  {
    if (ptr == nullptr) {
      ptr_offset = 0;
      assert(len == 0);
    } else {
      ptrdiff_t ptrdiff = (ptr - (const char *)this);
      assert(static_cast<int16_t>(ptrdiff) == ptrdiff && "data not close enough in memory to the CharData");
      ptr_offset = ptrdiff;
    }
    length = len;
    return *this;
  }

  const char *data() const
  {
    if (ptr_offset == 0)
      return nullptr;
    return (((const char *)this) + ptr_offset);
  }

  const std::string_view view() const
  {
    return {data(), length};
  }

  const std::string str() const
  {
    return {data(), length};
  }
};

template <typename T>
struct rational {
  T num, denom;
  operator float() const { return float(num) / denom; }
  operator double() const { return double(num) / denom; }

  inline bool operator==(const rational<T> &other) const
  {
    return num == other.num && denom == other.denom;
  }
};

using rational64s = rational<int32_t>;
using rational64u = rational<uint32_t>;

rational64u double_to_rational64u(double value, double accuracy = 1e-4);
rational64s double_to_rational64s(double value, double accuracy = 1e-4);

/** Variable length array */
template <typename T, uint8_t Max>
struct vla {
  std::array<T, Max> values;
  uint32_t num{0};

  inline void push_back(const T &v)
  {
    values[num++] = v;
  }
};

enum Orientation : uint16_t {
  HORIZONTAL = 1,
  MIRROR_HORIZONTAL = 2,
  ROTATE_180 = 3,
  MIRROR_VERTICAL = 4,
  MIRROR_HORIZONTAL_ROTATE_270CW = 5,
  ROTATE_90CW = 6,
  MIRROR_HORIZONTAL_ROTATE_90CW = 7,
  ROTATE_270CW = 8
};

inline const char *to_str(Orientation ori)
{
  switch (ori) {
    case HORIZONTAL: return "Horizontal";
    case MIRROR_HORIZONTAL: return "Mirror Horizontal";
    case ROTATE_180: return "Rotate 180";
    case MIRROR_VERTICAL: return "Mirror Vertical";
    case MIRROR_HORIZONTAL_ROTATE_270CW: return "Mirror Horizontal Rotate 270CW";
    case ROTATE_90CW: return "Rotate 90CW";
    case MIRROR_HORIZONTAL_ROTATE_90CW: return "Mirror Horizontal Rotate 90CW";
    case ROTATE_270CW: return "Rotate 270CW";
  }
  std::abort();
}

enum SubfileType {
  NONE,
  FULL_RESOLUTION,
  REDUCED_RESOLUTION,
  OTHER,
};

inline const char *to_str(SubfileType ft)
{
  switch (ft) {
    case NONE: return "None";
    case FULL_RESOLUTION: return "Full Resolution";
    case REDUCED_RESOLUTION: return "Reduced Resolution";
    case OTHER: return "OTHER";
  }
  std::abort();
}

enum class Illuminant : uint16_t {
  Unknown = 0,
  Daylight = 1,
  Fluorescent = 2,
  Tungsten_Incandescent_Light = 3,
  Flash = 4,
  Fine_Weather = 9,
  Cloudy_Weather = 10,
  Shade = 11,
  Daylight_Fluorescent = 12,    //  (D 5700 - 7100K)
  Day_White_Fluorescent = 13,   // (N 4600 - 5400K)
  Cool_White_Fluorescent = 14,  // (W 3900 - 4500K)
  White_Fluorescent = 15,       // (WW 3200 - 3700K)
  Standard_A = 17,              // Standard light A
  Standard_B = 18,
  Standard_C = 19,
  D55 = 20,
  D65 = 21,
  D75 = 22,
  D50 = 23,
  ISO_Studio_Tungsten = 24,
};

inline const char *to_str(Illuminant i)
{
#define X(v) \
  case Illuminant::v: return #v
  switch (i) {
    X(Unknown);
    X(Daylight);
    X(Fluorescent);
    X(Tungsten_Incandescent_Light);
    X(Flash);
    X(Fine_Weather);
    X(Cloudy_Weather);
    X(Shade);
    X(Daylight_Fluorescent);
    X(Day_White_Fluorescent);
    X(Cool_White_Fluorescent);
    X(White_Fluorescent);
    X(Standard_A);
    X(Standard_B);
    X(Standard_C);
    X(D55);
    X(D65);
    X(D75);
    X(D50);
    X(ISO_Studio_Tungsten);
  }
#undef X
  std::abort();
}

inline void illuminant_chromaticity(Illuminant i, double *x, double *y)
{
#define CASE(v) case Illuminant::v
#define RET(_x, _y) \
  *x = _x;          \
  *y = _y;          \
  return
  switch (i) {
    CASE(Unknown) :
      RET(0.3333, 0.3333);

    CASE(Daylight) :
      CASE(D65) :
      CASE(Fine_Weather) :
      RET(0.31272, 0.32903);

    CASE(Cloudy_Weather) :
      CASE(Shade) :
      CASE(D75) :
      RET(0.29902, 0.31485);

    CASE(Daylight_Fluorescent) :
      CASE(Day_White_Fluorescent) :
      RET(0.31310, 0.33727);  // I got nothing...

    CASE(Fluorescent) :
      CASE(Cool_White_Fluorescent) :
      RET(0.37208, 0.37529);
    CASE(White_Fluorescent) :
      RET(0.40910, 0.39430);

    CASE(Tungsten_Incandescent_Light) :
      CASE(ISO_Studio_Tungsten) :
      CASE(Standard_A) :
      RET(0.44757, 0.40745);

    CASE(Standard_B) :
      RET(0.34842, 0.35161);

    CASE(Standard_C) :
      RET(0.31006, 0.31616);

    CASE(Flash) :
      CASE(D55) :
      RET(0.33242, 0.34743);

    CASE(D50) :
      RET(0.34567, 0.35850);
  }
#undef CASE
#undef RET
  std::abort();
}

template <typename T>
struct Tag {
  bool is_set{false};
  uint16_t parsed_from{0};
  T value{};

  Tag &operator=(T v)
  {
    if constexpr (std::is_same_v<CharData, T>) {
      if (v.data() == nullptr || v.len == 0) {
        value.set(nullptr, 0);
        is_set = false;
        return *this;
      }
    }
    value = v;
    is_set = true;
    return *this;
  }

  template <typename O>
  Tag &operator=(O v)
  {
    if constexpr (std::is_same_v<std::string_view, O>) {
      if (v.data() == nullptr) {
        value.set(nullptr, 0);
        is_set = false;
        return *this;
      }
    }
    value = v;
    is_set = true;
    return *this;
  }

  explicit operator bool() const
    requires(!std::is_same_v<T, bool>)
  {
    return is_set;
  }

  operator const T &() const
    requires(!std::is_same_v<T, bool>)
  {
    return value;
  }

  const T &value_or(const T &fallback) const
  {
    if (is_set) {
      return value;
    } else {
      return fallback;
    }
  }

  T &operator->() { return value; }
  const T operator->() const { return value; }
  T &operator*() { return value; }
  const T operator*() const { return value; }

  void clear()
  {
    is_set = false;
    parsed_from = 0;
    value = {};
  }
};

struct DateTime {
  int32_t year{0};
  int8_t month{0};
  int8_t day{0};

  int8_t hour{0};
  int8_t minute{0};
  int8_t second{0};

  uint16_t millis{0};
  uint32_t timezone_offset{0};

  inline int64_t monotonic() const
  {
    int64_t m = ((year * 12) + month) * 31 + day;
    m = ((m * 24 + hour - timezone_offset) * 60 + minute) * 60 + second;
    m = m * 1000 + millis;
    return m;
  }
};

namespace tiff {
ParseResult<DateTime> parse_date_time(std::string_view str);
}

struct ImageData {
  SubfileType type{NONE};
  Tag<uint32_t> image_width;
  Tag<uint32_t> image_height;
  Tag<vla<uint16_t, 8>> bits_per_sample;
  Tag<uint16_t> compression;
  Tag<uint16_t> photometric_interpretation;
  Tag<Orientation> orientation;
  Tag<uint16_t> samples_per_pixel;
  Tag<rational64u> x_resolution;
  Tag<rational64u> y_resolution;
  Tag<uint16_t> resolution_unit;

  Tag<uint32_t> data_offset;
  Tag<uint32_t> data_length;

  Tag<uint16_t> planar_configuration;
  Tag<uint32_t> rows_per_strip;
  Tag<vla<uint32_t, 32>> strip_offsets;
  Tag<vla<uint32_t, 32>> strip_byte_counts;

  // As DNG's BlackLevel and WhiteLevel: in units of the raw samples.
  Tag<std::array<uint16_t, 4>> black_level;  ///< Per position of the 2x2 CFA repeat, row by row.
  Tag<uint16_t> white_level;                 ///< The level at which a raw sample clips.

  // DNG's DefaultCropOrigin and DefaultCropSize: the part of the image to show.
  Tag<std::array<uint32_t, 2>> default_crop_origin;
  Tag<std::array<uint32_t, 2>> default_crop_size;
};

/// The lens corrections a camera computed for its raw image, as curves over
/// the radius, linear between the knots (the control points: the radii the
/// camera gives values at). The radius is 0 at the centre of the reference
/// rectangle (in the raw image's pixels) and 1 at its half diagonal. All curves
/// are over the output (corrected) radius, vignetting included.
struct RadialLensCorrection {
  static constexpr int max_knots = 32;  ///< 16 can't follow the strongest polynomial distortions (Panasonic, Nikon, Olympus) within 0.05 px
  float ref_x{0}, ref_y{0}, ref_width{0}, ref_height{0};
  uint32_t num_knots{0};
  std::array<float, max_knots> radius{};
  /// An output pixel at radius r shows the image at radius r * distortion (green).
  std::array<float, max_knots> distortion{};
  /// Lateral chromatic aberration: red and blue are found at radius r * distortion * ca_red (ca_blue).
  std::array<float, max_knots> ca_red{}, ca_blue{};
  /// The brightness relative to the centre: divide by it to correct.
  std::array<float, max_knots> vignetting{};
  bool has_distortion{false};
  bool has_chromatic_aberration{false};
  bool has_vignetting{false};
};

struct ExifIFD {
  Tag<rational64u> exposure_time;
  Tag<rational64u> focal_length;
  Tag<rational64u> f_number;
  Tag<uint16_t> iso;
  Tag<uint16_t> exposure_program;
  Tag<DateTime> date_time_original;
  Tag<DateTime> date_time_digitized;

  Tag<CharData> exif_version;

  Tag<CharData> camera_owner_name;
  Tag<CharData> body_serial_number;

  Tag<std::array<rational64u, 4>> lens_specification;  ///< (MinFocalLen, MaxFocalLen, MinFNum@MinFL, MinFNum@MaxFL)
  Tag<CharData> lens_make;
  Tag<CharData> lens_model;  // Whatever the file says, or the only option identified by NeonEXIF.
  Tag<CharData> lens_serial_number;
  Tag<vla<std::string_view, 8>> possible_lenses;  // All options identified by NeonEXIF.

  Tag<CharData> image_title;
  Tag<CharData> photographer;
  Tag<CharData> image_editor;  ///< A person.
  Tag<CharData> raw_developing_software;
  Tag<CharData> image_editing_software;
  Tag<CharData> metadata_editing_software;
};

/// A white balance at a fixed colour temperature, as a camera's preset has it.
struct WhiteBalanceAtKelvin {
  uint16_t kelvin;
  vla<rational64u, 4> neutral;  ///< As ExifData::as_shot_neutral.
};

/// The camera's own white balance presets, each in the format of ExifData::as_shot_neutral.
/// The fluorescent ones are the EXIF LightSource classes, with their colour temperatures.
struct WhiteBalancePresets {
  Tag<vla<rational64u, 4>> daylight;
  Tag<vla<rational64u, 4>> cloudy;
  Tag<vla<rational64u, 4>> shade;
  Tag<vla<rational64u, 4>> tungsten;
  Tag<vla<rational64u, 4>> flash;
  Tag<vla<rational64u, 4>> fluorescent_daylight;    ///< D: 5700 - 7100 K
  Tag<vla<rational64u, 4>> fluorescent_day_white;   ///< N: 4600 - 5500 K
  Tag<vla<rational64u, 4>> fluorescent_cool_white;  ///< W: 3800 - 4500 K
  Tag<vla<rational64u, 4>> fluorescent_white;       ///< WW: 3250 - 3800 K
  Tag<vla<rational64u, 4>> fluorescent_warm_white;  ///< L: 2600 - 3250 K
  vla<WhiteBalanceAtKelvin, 16> kelvin;             ///< In the order the file lists them.
};

struct NikonMakernote {
  Tag<std::array<char, 4>> version;
  Tag<std::array<uint16_t, 2>> iso;
  Tag<CharData> color_mode;
  Tag<CharData> quality;
  Tag<CharData> white_balance;
  Tag<CharData> sharpness;
  Tag<CharData> focus_mode;
  Tag<CharData> flash_setting;
  Tag<CharData> flash_type;
  Tag<uint8_t> lens_type;
  Tag<std::array<rational64u, 4>> lens_specification;
  Tag<uint16_t> nef_compression;
  Tag<CharData> linearization_table;
  Tag<uint32_t> shutter_count;
  Tag<CharData> serial_number;
  Tag<std::array<uint8_t, 8>> f_mount_lens_identifier;
  Tag<uint16_t> z_mount_lens_identifier;

  enum NikonMount {
    F_Mount,
    Z_Mount,
    One_Mount
  };
  Tag<NikonMount> lens_mount;

  // From NEFInfo (tag 0xc7d5 of the raw image's IFD; Z-series and some others), as
  // written: polynomials over the radius (1 = the raw image's half diagonal), the
  // highest power first.
  Tag<uint8_t> distortion_correction;  ///< 0 no lens, 1 on (optional), 2 off, 3 on (required).
  /// P(r), r^4..r^0: a raw pixel at radius r belongs at radius r * (1 - P(r)).
  Tag<std::array<rational64s, 5>> distortion_coefficients;
  /// The camera's own JPEG is the corrected image enlarged by 1 + this, to fill the frame.
  Tag<rational64s> distortion_crop_scale;
  /// r^8..r^0 (the last is 1): a gain over the radius. Unverified: not mapped to lens_correction.
  Tag<std::array<rational64s, 9>> vignette_coefficients;
  /// Q(r), r^3..r^0: red (blue) is found at radius r * (1 + Q(r)) of green's.
  Tag<std::array<rational64s, 4>> ca_red_coefficients;
  Tag<std::array<rational64s, 4>> ca_blue_coefficients;
};

struct CanonMakernote {
  Tag<uint16_t> lens_type;
  Tag<uint16_t> min_focal_length;
  Tag<uint16_t> max_focal_length;

  Tag<uint32_t> serial_number;
  Tag<CharData> internal_serial_number;
  Tag<CharData> lens_serial_number;

  // From the ColorData block (0x4001), as the camera wrote them: R, G, G, B.
  Tag<int16_t> color_data_version;
  Tag<std::array<int16_t, 4>> wb_levels;  ///< As shot.
  Tag<std::array<int16_t, 4>> wb_levels_auto;
};

struct SonyMakernote {
  // From the encrypted SR2 block (DNGPrivateData), as the camera wrote them.
  // The levels are on a 14-bit scale, whatever the raw's bit depth.
  Tag<std::array<uint16_t, 4>> black_level;  ///< R, G, G, B.
  Tag<vla<uint16_t, 3>> white_level;         ///< R, G, B.
  Tag<std::array<int16_t, 4>> wb_levels;     ///< As shot: R, G, G, B.
  Tag<std::array<int16_t, 4>> wb_levels_auto;
  Tag<rational64u> min_focal_length;
  Tag<rational64u> max_focal_length;
  Tag<rational64u> max_aperture_at_min_focal;
  Tag<rational64u> max_aperture_at_max_focal;

  // In the raw image's IFD (not encrypted), as the camera wrote them: a count
  // of knots n, then n values (vignetting, distortion) or 2n (red, then blue).
  Tag<vla<int16_t, 17>> vignetting_corr_params;
  Tag<vla<int16_t, 33>> chromatic_aberration_corr_params;
  Tag<vla<int16_t, 17>> distortion_corr_params;
};

struct OlympusMakernote {
  // As the camera wrote them. White balance levels are the multipliers of red
  // and blue times 256 (green is 256), from ImageProcessing (0x2040), or from
  // RawInfo (0x3000) on older compacts.
  Tag<std::array<uint16_t, 2>> red_blue_balance;  ///< The main IFD's RedBalance and BlueBalance.
  Tag<std::array<uint16_t, 2>> wb_rb_levels;      ///< As shot.
  Tag<std::array<uint16_t, 2>> wb_rb_levels_auto;
  /// The presets at 3000, 3300, 3600, 3900, 4000, 4300, 4500, 4800, 5300, 6000,
  /// 6600 and 7500 K; those at 4000, 4500 and 6600 K are the fluorescent ones.
  std::array<Tag<std::array<uint16_t, 2>>, 12> wb_rb_levels_kelvin;
  std::array<Tag<std::array<uint16_t, 2>>, 4> wb_rb_levels_custom;  ///< CWB1 .. CWB4: measured by the user.
  Tag<std::array<uint16_t, 2>> wb_rb_levels_flash;
  Tag<std::array<uint32_t, 4>> crop;  ///< Left, top, width, height of the image shown, in the raw's pixels.
  /// ImageProcessing 0x150a: k2, k4, k6, s. A pixel at radius r of the image
  /// shown (1 = its half diagonal) shows the raw at r s (1 + k2 (r s)^2 + k4 (r s)^4 + k6 (r s)^6).
  Tag<std::array<float, 4>> distortion_params;
  /// ImageProcessing 0x150c: red c0, c2, c4, blue c0, c2, c4. At radius R in
  /// the raw (as above), red is at R (1 + c0 + c2 R^2 + c4 R^4).
  Tag<std::array<float, 6>> chromatic_aberration_params;
};

struct PanasonicMakernote {
  // From IFD0 of the RW2, as the camera wrote them.
  Tag<std::array<uint16_t, 4>> sensor_borders;  ///< Top, left, bottom, right: the image shown, in raw pixels.
  Tag<std::array<uint16_t, 3>> wb_levels;       ///< As shot: R, G, B (G is 256 or a little above).
  /// The white balance presets (WBInfo2): EXIF LightSource, then R, G, B (G = 256).
  Tag<vla<std::array<uint16_t, 4>, 7>> wb_presets;
  /// DistortionInfo: 16 values, among which the polynomial's coefficients and the
  /// radius (in raw pixels) it is normalized to.
  Tag<std::array<int16_t, 16>> distortion_info;
  // From the CameraIFD (0x120, newer bodies): 1024 = the green level.
  Tag<uint16_t> wb_red_level_auto;
  Tag<uint16_t> wb_blue_level_auto;
};

struct FujifilmMakernote {
  // From the maker note (in the EXIF of the RAF's embedded JPEG).
  Tag<CharData> internal_serial_number;  ///< The camera's model ID, a serial number and its date of manufacture.
  Tag<uint16_t> crop_mode;               ///< 2, 4: a 1.25x crop (sports finder, electronic shutter); 8: digital tele-converter.

  // From the RAF directory, in pixels of the raw image as a raw decoder sees it.
  Tag<std::array<uint16_t, 2>> raw_image_full_size;  ///< Width, height.
  Tag<std::array<uint16_t, 2>> raw_image_crop_origin;
  Tag<std::array<uint16_t, 2>> raw_image_crop_size;  ///< The part of the image to show.
  Tag<std::array<uint16_t, 4>> wb_grgb_levels;       ///< As shot (the older bodies): G, R, G, B.
  Tag<std::array<uint16_t, 4>> wb_grgb_levels_auto;

  // From the FujiIFD (the newer bodies), as the camera wrote them.
  Tag<std::array<uint32_t, 3>> wb_grb_levels;  ///< As shot: G, R, B.
  Tag<std::array<uint32_t, 3>> wb_grb_levels_auto;
  /// A scale, then the knots' radii, then the values per knot (red, then blue for the aberration).
  Tag<vla<float, 43>> geometric_distortion_params;
  Tag<vla<float, 31>> chromatic_aberration_params;
  Tag<vla<float, 64>> vignetting_params;
};

struct ExifData {
  FileType file_type;
  FileTypeVariant file_type_variant;
  std::endian byte_order;

  std::array<ImageData, 5> images;
  int num_images{0};

  Tag<CharData> copyright;
  Tag<CharData> artist;
  Tag<CharData> make;
  Tag<CharData> model;
  Tag<CharData> software;
  Tag<CharData> processing_software;
  Tag<DateTime> date_time;

  Tag<vla<rational64s, 12>> color_matrix_1;
  Tag<vla<rational64s, 12>> color_matrix_2;
  Tag<vla<rational64s, 12>> reduction_matrix_1;
  Tag<vla<rational64s, 12>> reduction_matrix_2;
  Tag<vla<rational64s, 12>> calibration_matrix_1;
  Tag<vla<rational64s, 12>> calibration_matrix_2;
  Tag<Illuminant> calibration_illuminant_1;
  Tag<Illuminant> calibration_illuminant_2;
  Tag<vla<rational64u, 4>> as_shot_neutral;
  Tag<vla<rational64u, 4>> auto_neutral;  ///< What the camera's auto white balance chose, as as_shot_neutral.
  Tag<std::array<rational64u, 2>> as_shot_white_xy;
  Tag<vla<rational64u, 4>> analog_balance;
  WhiteBalancePresets white_balance_presets;
  Tag<RadialLensCorrection> lens_correction;  ///< What the camera computed for this shot's lens and settings.

  Tag<rational64s> apex_aperture_value;
  Tag<rational64s> apex_shutter_speed_value;

  ExifIFD exif;

  // clang-format off
  std::variant<std::monostate
    , NikonMakernote
    , CanonMakernote
    , SonyMakernote
    , OlympusMakernote
    , PanasonicMakernote
    , FujifilmMakernote
  > makernote;
  // clang-format on

  uint32_t string_data_ptr{0};
  char string_data[4096];

  ExifData() = default;
  ExifData &operator=(const ExifData &o)
  {
    std::memcpy((void *)this, (void *)&o, sizeof(ExifData));
    return *this;
  }
  ExifData &operator=(ExifData &&o)
  {
    if (this == &o) {
      return *this;
    }
    std::memcpy((void *)this, (void *)&o, sizeof(ExifData));
    return *this;
  }
  ExifData(const ExifData &o)
  {
    operator=(o);
  }
  ExifData(ExifData &&o)
  {
    operator=(std::move(o));
  }

  const ImageData *full_resolution_image(bool relaxed) const
  {
    for (int i = 0; i < num_images; ++i) {
      if (images[i].type == FULL_RESOLUTION) {
        return &images[i];
      }
    }
    if (relaxed && num_images > 0) {
      uint64_t max_pixels = 0;
      int max_idx = 0;
      for (int i = 0; i < num_images; ++i) {
        uint64_t pc = images[i].image_width * images[i].image_height;
        if (pc > max_pixels) {
          max_pixels = pc;
          max_idx = i;
        }
      }
      return &images[max_idx];
    }
    return nullptr;
  }

  std::string_view store_string_data(const char *ptr, uint32_t count = 0)
  {
    if (count == 0) {
      count = std::strlen(ptr);
      if (count == 0) {
        return {nullptr, 0};
      }
    }
    if (string_data_ptr + count < sizeof(string_data)) {
      char *dst = &string_data[string_data_ptr];
      std::memcpy(dst, ptr, count);
      string_data[string_data_ptr + count] = 0;
      string_data_ptr += count + 1;
      return {dst, (size_t)count};
    } else {
      return {};
    }
  }

  std::string_view store_string_data(const std::string &str)
  {
    return store_string_data(str.data(), str.length());
  }

  std::string_view store_string_data(std::string_view str)
  {
    return store_string_data(str.data(), str.length());
  }
};

ParseResult<ExifData> read_exif(
  const char *buffer,
  size_t length,
  FileType *ft = nullptr,
  FileTypeVariant *fvt = nullptr
);

/// `path` is UTF-8.
ParseResult<ExifData> read_exif(
  std::string_view path,
  FileType *ft = nullptr,
  FileTypeVariant *fvt = nullptr
);

/**
 * This function combines information in exif.lens_model, and exif.possible_lenses.
 * It's goal is to use real-world known lenses indicated in possible_lenses with
 * whatever is in the exif.lens_model. Some cameras actually write which lens it is
 * dispite the fact that the possible_lenses mechanism identifies multiple options.
 * We can't just use what exif.lens_model says if it's present, because some cameras
 * also store a generic name, such as "24-70mm", as a best effort without actually knowing
 * the commercial name of the lens. Possible lenses is guaranteed to list existing lenses.
 */
std::array<std::string_view, 8> resolve_lens_possibilities(const ExifData &data);

std::pair<std::string_view, std::string_view> normalize_maker_and_model(std::string_view maker, std::string_view model);

size_t write_exif_data(const ExifData &data, std::vector<uint8_t> &output);

std::vector<uint8_t> generate_exif_jpeg_binary_data(const ExifData &data);

}  // namespace nexif
