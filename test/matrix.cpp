#include <algorithm>
#include <cstdio>
#include <chrono>
#include <string>
#include <vector>

#include <dirent.h>
#include <sys/stat.h>

#include "neonexif/neonexif.hpp"

#define PRINT_MARK(_tag) std::printf("%s ", data._tag.is_set ? "\033[32mX\033[0m" : "\033[31m_\033[0m");

/// Every file under dir, recursively (a POSIX tool: opendir/readdir).
static void list_files(const std::string &dir, std::vector<std::string> &out)
{
  DIR *d = opendir(dir.c_str());
  if (!d) {
    return;
  }
  while (struct dirent *e = readdir(d)) {
    if (e->d_name[0] == '.' && (e->d_name[1] == 0 || (e->d_name[1] == '.' && e->d_name[2] == 0))) {
      continue;
    }
    std::string p = dir + "/" + e->d_name;
    struct stat st;
    if (stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
      list_files(p, out);
    } else {
      out.push_back(std::move(p));
    }
  }
  closedir(d);
}

void print_mark_str(const nexif::Tag<nexif::CharData> &tag, int w)
{
  if (tag.is_set) {
    size_t s = std::min(int(tag.value.length), w);
    while (s > 0 && tag.value.data() + s - 1 == 0) {
      s--;
    }
    std::printf(" \033[32m%-*.*s\033[0m", w, int(s), tag.value.data());
  } else {
    std::printf(" \033[31m%-*s\033[0m", w, "(null)");
  }
}

void print_col_header(int &col, int w, const char *title)
{
  static std::vector<int> offsets;
  size_t oi = 0;
  for (int i = 0; i < col; ++i) {
    if (oi < offsets.size()) {
      if (offsets[oi] == i) {
        putchar('|');
        oi++;
      } else {
        putchar(' ');
      }
    } else {
      putchar(' ');
    }
  }
  std::printf(".- %s\n", title);
  offsets.push_back(col);
  col += w;
}

int main(int argc, char **argv)
{
  nexif::enable_debug_print = getenv("NEONEXIF_DEBUG");
  if (argc != 2) {
    std::printf("Usage: %s <dir>\n", argv[0]);
    return 1;
  }

  std::printf("Walking %s ...\n\n", argv[1]);

  int col = 0;
  print_col_header(col, 2, "img0 width");
  print_col_header(col, 2, "img0 height");
  print_col_header(col, 2, "img0 samples/pixel");
  col += 2;
  print_col_header(col, 2, "date-time original");
  print_col_header(col, 2, "f-number");
  print_col_header(col, 2, "focal length");
  print_col_header(col, 2, "iso");
  print_col_header(col, 2, "lens specification");
  col += 2;
  print_col_header(col, 2, "artist");
  print_col_header(col, 2, "copyright");
  print_col_header(col, 2, "software");
  col += 2;
  print_col_header(col, 2, "color_matrix_1");
  print_col_header(col, 2, "color_matrix_2");
  print_col_header(col, 2, "calibration_illuminant_1");
  print_col_header(col, 2, "calibration_illuminant_2");
  print_col_header(col, 2, "as_shot_neutral");
  print_col_header(col, 2, "as_shot_white_xy");
  print_col_header(col, 2, "analog_balance");

  const std::string dir = argv[1];
  std::vector<std::string> files;
  list_files(dir, files);
  std::sort(files.begin(), files.end());
  for (const std::string &file : files) {
    struct stat st;
    if (stat(file.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
      continue;
    }
    size_t fs = size_t(st.st_size);
    if (fs < 20'000) {
      continue;
    }
    const size_t slash = file.find_last_of('/');
    const std::string name = slash == std::string::npos ? file : file.substr(slash + 1);
    if (name == "silvernode.thumb_db") {
      continue;
    }
    const size_t dot = name.find_last_of('.');
    std::string ext = dot == std::string::npos ? std::string() : name.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (ext == ".exe" || ext == ".zip" || ext == ".7z") {
      continue;
    }
    std::string relpath = file.substr(std::min(file.size(), dir.size() + 1));

    auto t0 = std::chrono::high_resolution_clock::now();
    nexif::FileType ft;
    nexif::FileTypeVariant ftv;
    auto result = nexif::read_exif(file, &ft, &ftv);
    auto t1 = std::chrono::high_resolution_clock::now();

    if (!result) {
      auto err = result.error();
      std::printf("%s: Error %s: %s %s\n", relpath.c_str(), nexif::to_str(err.code), err.message, err.what);
      continue;
    }
    auto data = result.value();

    PRINT_MARK(images[0].image_width);
    PRINT_MARK(images[0].image_height);
    PRINT_MARK(images[0].samples_per_pixel);
    std::printf("| ");
    PRINT_MARK(exif.date_time_original);
    PRINT_MARK(exif.f_number);
    PRINT_MARK(exif.focal_length);
    PRINT_MARK(exif.iso);
    PRINT_MARK(exif.lens_specification);

    std::printf("| ");
    PRINT_MARK(artist);
    PRINT_MARK(copyright);
    PRINT_MARK(software);
    std::printf("| ");
    PRINT_MARK(color_matrix_1);
    PRINT_MARK(color_matrix_2);
    PRINT_MARK(calibration_illuminant_1);
    PRINT_MARK(calibration_illuminant_2);
    PRINT_MARK(as_shot_neutral);
    PRINT_MARK(as_shot_white_xy);
    PRINT_MARK(analog_balance);

    std::printf(" |  ");

    print_mark_str(data.make, 20);
    print_mark_str(data.model, 25);
    print_mark_str(data.exif.body_serial_number, 14);
    if (data.exif.possible_lenses.value.num) {
      auto name = data.exif.possible_lenses.value.values[0];
      std::printf(" \033[32m%-*.*s\033[0m", 42, std::min(42, int(name.size())), name.data());
    } else if (data.exif.lens_model) {
      // print_mark_str(data.exif.lens_make, 15);
      print_mark_str(data.exif.lens_model, 42);
    } else {
      std::string_view n = "(null)";
      std::printf(" \033[31m%-*.*s\033[0m", 42, int(n.size()), n.data());
    }
    print_mark_str(data.exif.lens_serial_number, 14);

    std::printf("| ");

    if (const nexif::ImageData *img = data.full_resolution_image(true)) {
      printf("%4d x %4d", img->image_width.value_or(0), img->image_height.value_or(0));
    } else {
      printf("\033[31mno full-res\033[0m");
    }
    std::printf(" | ");

    if (auto &dt = data.exif.date_time_original; dt.is_set) {
      auto v = dt.value;
      printf(
        "%04d-%02d-%02d %02d:%02d:%02d.%03d+%03d",
        v.year, v.month, v.day,
        v.hour, v.minute, v.second, v.millis,
        v.timezone_offset
      );
    } else {
      printf("\033[2m(not set)                  \033[0m");
    }

    double us = std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count() * 1e-3;
    printf(" \033[34m%5.0fus\033[0m", us);
    printf(" \033[2m\033[33m%8s\033[0m", nexif::to_str(ft, ftv));

    printf("  %s\n", relpath.c_str());
  }
}
