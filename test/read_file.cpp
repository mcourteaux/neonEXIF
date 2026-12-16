#include <cstdio>
#include <iostream>
#include <chrono>

#include "neonexif/neonexif.hpp"

std::ostream &operator<<(std::ostream &o, const uint8_t &r)
{
  return o << (unsigned)r << "_u8";
}
std::ostream &operator<<(std::ostream &o, const int8_t &r)
{
  return o << (int)r << "_i8";
}

std::ostream &operator<<(std::ostream &o, const nexif::rational64u &r)
{
  o << r.num << "/" << r.denom;
  if (r.denom != 0) {
    o << " = " << (double(r.num) / r.denom);
  }
  return o;
}
std::ostream &operator<<(std::ostream &o, const nexif::rational64s &r)
{
  o << r.num << "/" << r.denom;
  if (r.denom != 0) {
    o << " = " << (double(r.num) / r.denom);
  }
  return o;
}

std::ostream &operator<<(std::ostream &o, const nexif::CharData &d)
{
  if (d.ptr_offset) {
    return o << "\"\033[32m" << d.data() << "\033[0m\"  \033[2m(ptr_offset=" << d.ptr_offset << ", len=" << d.length << ")\033[0m";
  }
  return o << "(None)";
}

std::ostream &operator<<(std::ostream &o, const nexif::DateTime &d)
{
  char buffer[64];
  std::snprintf(
    buffer, sizeof(buffer),
    "%d-%02d-%02d %d:%02d:%02d.%03d+%03d",
    d.year, d.month, d.day, d.hour, d.minute, d.second, d.millis, d.timezone_offset
  );
  o << buffer;
  return o;
}

std::ostream &operator<<(std::ostream &o, nexif::Orientation ori)
{
  return o << to_str(ori);
}

std::ostream &operator<<(std::ostream &o, nexif::Illuminant illum)
{
  return o << to_str(illum);
}

std::ostream &operator<<(std::ostream &o, nexif::NikonMakernote::NikonMount mount)
{
  switch (mount) {
    case nexif::NikonMakernote::F_Mount:
      o << "F-mount";
      break;
    case nexif::NikonMakernote::Z_Mount:
      o << "Z-mount";
      break;
    case nexif::NikonMakernote::One_Mount:
      o << "1-mount";
      break;
  }
  return o;
}

template <typename T, uint8_t C>
std::ostream &operator<<(std::ostream &o, const nexif::vla<T, C> &array)
{
  for (int i = 0; i < array.num; ++i) {
    if (i > 0) {
      o << ",  ";
    }
    o << array.values[i];
  }
  o << "  (" << (int)array.num << "elems/" << (int)C << "cap)";
  return o;
}

template <typename T, size_t C>
std::ostream &operator<<(std::ostream &o, const std::array<T, C> &array)
{
  for (size_t i = 0; i < C; ++i) {
    if (i > 0) {
      o << ",  ";
    }
    o << array[i];
  }
  return o;
}

#define print_tag(data, tag)                             \
  {                                                      \
    std::printf(                                         \
      " -> \033[%dm%04x\033[0m \033[33m" #tag "\033[0m", \
      data.tag.is_set ? 32 : 31, data.tag.parsed_from    \
    );                                                   \
    if (data.tag.is_set) {                               \
      using t = std::decay_t<decltype(data.tag.value)>;  \
      std::cout << " = " << data.tag.value;              \
    } else {                                             \
      std::cout << " \033[2m(not set)\033[0m";           \
    }                                                    \
    std::cout << "\n";                                   \
  }

void print_image(const nexif::ImageData &id)
{
  std::printf("Type: %s\n", nexif::to_str(id.type));
  print_tag(id, image_width);
  print_tag(id, image_height);
  print_tag(id, compression);
  print_tag(id, bits_per_sample);
  print_tag(id, photometric_interpretation);
  print_tag(id, orientation);
  print_tag(id, samples_per_pixel);
  print_tag(id, x_resolution);
  print_tag(id, y_resolution);
  print_tag(id, resolution_unit);
  print_tag(id, data_offset);
  print_tag(id, data_length);
  print_tag(id, strip_offsets);
  print_tag(id, strip_byte_counts);
  print_tag(id, rows_per_strip);
  print_tag(id, planar_configuration);
  print_tag(id, black_level);
  print_tag(id, white_level);
  print_tag(id, default_crop_origin);
  print_tag(id, default_crop_size);
}

int main(int argc, char **argv)
{
  nexif::enable_debug_print = true;
  if (argc == 2) {
    std::printf("Reading %s\n", argv[1]);
    auto t0 = std::chrono::high_resolution_clock::now();
    auto result = nexif::read_exif(std::string_view(argv[1]));
    auto t1 = std::chrono::high_resolution_clock::now();
    if (result) {
      const nexif::ExifData &exif = result.value();
      std::printf("Parse successful.\n");
      if (result.warnings.empty()) {
        std::printf("No Warnings.\n");
      } else {
        std::printf("%zu Warnings:\n", result.warnings.size());
      }
      for (auto warn : result.warnings) {
        std::printf("  Message: %s\n", warn.msg);
        if (warn.what) {
          std::printf("  ^>  What   : %s\n", warn.what);
        }
      }
      std::printf("File type: %s\n", nexif::to_str(exif.file_type));

      std::printf("Endianness: %s\n", exif.byte_order == std::endian::little ? "little" : "big");

      print_tag(exif, date_time);
      print_tag(exif, copyright);
      print_tag(exif, artist);
      print_tag(exif, make);
      print_tag(exif, model);
      print_tag(exif, software);

      print_tag(exif, color_matrix_1);
      print_tag(exif, color_matrix_2);
      print_tag(exif, calibration_matrix_1);
      print_tag(exif, calibration_matrix_2);
      print_tag(exif, calibration_illuminant_1);
      print_tag(exif, calibration_illuminant_2);
      print_tag(exif, as_shot_neutral);
      print_tag(exif, auto_neutral);
      print_tag(exif, as_shot_white_xy);
      print_tag(exif, analog_balance);
      print_tag(exif, apex_aperture_value);
      print_tag(exif, apex_shutter_speed_value);

      std::printf("White balance presets:\n");
      print_tag(exif.white_balance_presets, daylight);
      print_tag(exif.white_balance_presets, cloudy);
      print_tag(exif.white_balance_presets, shade);
      print_tag(exif.white_balance_presets, tungsten);
      print_tag(exif.white_balance_presets, flash);
      print_tag(exif.white_balance_presets, fluorescent_daylight);
      print_tag(exif.white_balance_presets, fluorescent_day_white);
      print_tag(exif.white_balance_presets, fluorescent_cool_white);
      print_tag(exif.white_balance_presets, fluorescent_white);
      print_tag(exif.white_balance_presets, fluorescent_warm_white);
      for (uint32_t i = 0; i < exif.white_balance_presets.kelvin.num; ++i) {
        const nexif::Tag<nexif::WhiteBalanceAtKelvin> &k = exif.white_balance_presets.kelvin.values[i];
        std::printf(" -> \033[32m%04x\033[0m ", k.parsed_from);
        std::cout << k.value.kelvin << " K = " << k.value.neutral << "\n";
      }

      if (exif.lens_correction) {
        const nexif::RadialLensCorrection &lc = exif.lens_correction.value;
        std::printf("Lens correction: %u knots, radius 1 = half diagonal of %g x %g at %g, %g\n", lc.num_knots, lc.ref_width,
                    lc.ref_height, lc.ref_x, lc.ref_y);
        for (uint32_t i = 0; i < lc.num_knots; ++i) {
          std::printf(" -> r %.3f: distortion %.5f  CA red %.6f blue %.6f  vignetting %.4f\n", lc.radius[i], lc.distortion[i],
                      lc.has_chromatic_aberration ? lc.ca_red[i] : 1.0f, lc.has_chromatic_aberration ? lc.ca_blue[i] : 1.0f,
                      lc.has_vignetting ? lc.vignetting[i] : 1.0f);
        }
      }

      std::printf("EXIF:\n");
      print_tag(exif.exif, exposure_time);
      print_tag(exif.exif, f_number);
      print_tag(exif.exif, iso);
      print_tag(exif.exif, exposure_program);
      print_tag(exif.exif, focal_length);
      print_tag(exif.exif, date_time_original);
      print_tag(exif.exif, date_time_digitized);

      print_tag(exif.exif, exif_version);
      print_tag(exif.exif, camera_owner_name);
      print_tag(exif.exif, body_serial_number);
      print_tag(exif.exif, lens_specification);
      print_tag(exif.exif, lens_make);
      print_tag(exif.exif, lens_model);
      print_tag(exif.exif, lens_serial_number);
      print_tag(exif.exif, possible_lenses);
      print_tag(exif.exif, image_title);
      print_tag(exif.exif, photographer);
      print_tag(exif.exif, image_editor);
      print_tag(exif.exif, raw_developing_software);
      print_tag(exif.exif, image_editing_software);
      print_tag(exif.exif, metadata_editing_software);

      for (int image_idx = 0; image_idx < exif.num_images; ++image_idx) {
        std::printf("Image #%d:\n", image_idx);
        print_image(exif.images[image_idx]);
      }

      if (exif.makernote.index() != 0) {
        std::printf("MakerNote:");
        if (auto *nikon = std::get_if<nexif::NikonMakernote>(&exif.makernote)) {
          std::printf(" (Nikon)\n");
          print_tag((*nikon), version);
          print_tag((*nikon), iso);
          print_tag((*nikon), sharpness);
          print_tag((*nikon), quality);
          print_tag((*nikon), nef_compression);
          print_tag((*nikon), color_mode);
          print_tag((*nikon), flash_setting);
          print_tag((*nikon), flash_type);
          print_tag((*nikon), lens_type);
          print_tag((*nikon), lens_specification);
          print_tag((*nikon), shutter_count);
          print_tag((*nikon), serial_number);
          print_tag((*nikon), lens_mount);
          print_tag((*nikon), f_mount_lens_identifier);
          print_tag((*nikon), z_mount_lens_identifier);
          print_tag((*nikon), distortion_correction);
          print_tag((*nikon), distortion_coefficients);
          print_tag((*nikon), distortion_crop_scale);
          print_tag((*nikon), vignette_coefficients);
          print_tag((*nikon), ca_red_coefficients);
          print_tag((*nikon), ca_blue_coefficients);
        } else if (auto *canon = std::get_if<nexif::CanonMakernote>(&exif.makernote)) {
          std::printf(" (Canon)\n");
          print_tag((*canon), lens_serial_number);
          print_tag((*canon), lens_type);
          print_tag((*canon), min_focal_length);
          print_tag((*canon), max_focal_length);
          print_tag((*canon), serial_number);
          print_tag((*canon), internal_serial_number);
        } else if (auto *sony = std::get_if<nexif::SonyMakernote>(&exif.makernote)) {
          std::printf(" (Sony)\n");
          print_tag((*sony), black_level);
          print_tag((*sony), white_level);
          print_tag((*sony), wb_levels);
          print_tag((*sony), wb_levels_auto);
          print_tag((*sony), min_focal_length);
          print_tag((*sony), max_focal_length);
          print_tag((*sony), max_aperture_at_min_focal);
          print_tag((*sony), max_aperture_at_max_focal);
        } else if (auto *panasonic = std::get_if<nexif::PanasonicMakernote>(&exif.makernote)) {
          std::printf(" (Panasonic)\n");
          print_tag((*panasonic), sensor_borders);
          print_tag((*panasonic), wb_levels);
          print_tag((*panasonic), wb_red_level_auto);
          print_tag((*panasonic), wb_blue_level_auto);
          print_tag((*panasonic), distortion_info);
          for (uint32_t i = 0; i < panasonic->wb_presets.value.num; ++i) {
            const auto &p = panasonic->wb_presets.value.values[i];
            std::printf(" -> WB preset: LightSource %u: R %u G %u B %u\n", p[0], p[1], p[2], p[3]);
          }
        } else if (auto *fuji = std::get_if<nexif::FujifilmMakernote>(&exif.makernote)) {
          std::printf(" (Fujifilm)\n");
          print_tag((*fuji), internal_serial_number);
          print_tag((*fuji), crop_mode);
          print_tag((*fuji), raw_image_full_size);
          print_tag((*fuji), raw_image_crop_origin);
          print_tag((*fuji), raw_image_crop_size);
          print_tag((*fuji), wb_grgb_levels);
          print_tag((*fuji), wb_grgb_levels_auto);
          print_tag((*fuji), wb_grb_levels);
          print_tag((*fuji), wb_grb_levels_auto);
          print_tag((*fuji), geometric_distortion_params);
          print_tag((*fuji), chromatic_aberration_params);
          print_tag((*fuji), vignetting_params);
        } else {
          std::printf(" (Unknown)\n");
        }
      }

    } else {
      nexif::ParseError error = result.error();
      std::printf("Error code: %d\nMessage: %s\n", error.code, error.message);
      if (error.what) {
        std::printf("What: %s\n", error.what);
      }
      return 1;
    }
    double ms = std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count() * 1e-6;
    std::printf("Time elapsed: %f ms\n", ms);
  } else {
    printf("Usage: %s <filename>\n", argv[0]);
    return 1;
  }
  return 0;
}
