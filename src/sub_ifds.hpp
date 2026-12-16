#pragma once

// The IFDs reached through a pointer tag from another IFD (the EXIF IFD, the
// MakerNotes, Sony's SR2Private), parsed on their own: the TIFF walk enters them
// through these, and so do containers that hand out such blocks directly (CR3's
// CMT boxes).

#include "neonexif/neonexif.hpp"
#include "neonexif/reader.hpp"

#include <cstdint>
#include <optional>

namespace nexif {

namespace tiff {
std::optional<ParseError> parse_exif_ifd(Reader &r, ExifData &data, uint32_t exif_offset, uint32_t *next_offset);
}  // namespace tiff

namespace makernote::canon {
std::optional<ParseError> parse_makernote(Reader &r, ExifData &data);
}  // namespace makernote::canon

namespace makernote::nikon {
std::optional<ParseError> parse_makernote(Reader &r, ExifData &data);
}  // namespace makernote::nikon

namespace makernote::sony {
/// SR2Private (at `offset`, from DNGPrivateData) and the encrypted SR2SubIFD it points to.
std::optional<ParseError> parse_sr2_private(Reader &r, ExifData &data, uint32_t offset);
/// Once every IFD is read: fills in what also depends on other IFDs (the raw
/// image's bit depth, the EXIF lens specification).
void finish(ExifData &data);
}  // namespace makernote::sony

namespace tiff {
struct ifd_entry;
}  // namespace tiff

namespace makernote::panasonic {
/// One entry of IFD0 of an RW2: true if it is one of Panasonic's that is read.
ParseResult<bool> parse_rw2_ifd0_entry(Reader &r, ExifData &data, const tiff::ifd_entry &entry);
/// Once every IFD is read: the white balances and the lens correction.
void finish(ExifData &data);
}  // namespace makernote::panasonic

}  // namespace nexif
