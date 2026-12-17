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

/// The EXIF of a file (or of a TIFF structure inside one): detects its type and parses it.
std::optional<ParseError> read_exif(Reader &r, ExifData &data, FileType *ft, FileTypeVariant *ftv);

namespace tiff {
std::optional<ParseError> parse_exif_ifd(Reader &r, ExifData &data, uint32_t exif_offset, uint32_t *next_offset);
}  // namespace tiff

namespace makernote::canon {
std::optional<ParseError> parse_makernote(Reader &r, ExifData &data);
}  // namespace makernote::canon

namespace canon {
/// A CR3 file: its IFD0, EXIF and MakerNote (CMT1 to CMT3 boxes), and the
/// MakerNote of its timed metadata.
std::optional<ParseError> read_cr3(Reader &r, ExifData &data);
}  // namespace canon


namespace makernote::nikon {
std::optional<ParseError> parse_makernote(Reader &r, ExifData &data);
/// NEFInfo (tag 0xc7d5 of the raw image's IFD, `length` bytes at `offset`): the lens corrections.
std::optional<ParseError> parse_nef_info(Reader &r, ExifData &data, uint32_t offset, uint32_t length);
/// Once every IFD is read: lens_correction, from NEFInfo and the raw image's size.
void finish(ExifData &data);
}  // namespace makernote::nikon

namespace makernote::sony {
/// SR2Private (at `offset`, from DNGPrivateData) and the encrypted SR2SubIFD it points to.
std::optional<ParseError> parse_sr2_private(Reader &r, ExifData &data, uint32_t offset);
/// Once every IFD is read: fills in what also depends on other IFDs (the raw
/// image's bit depth, the EXIF lens specification).
void finish(ExifData &data);
}  // namespace makernote::sony

namespace makernote::olympus {
/// The MakerNote at `offset` (its "OLYMP\0", "OLYMPUS\0" or "OM SYSTEM\0" header included).
std::optional<ParseError> parse_makernote(Reader &r, ExifData &data, uint32_t offset, uint32_t length);
/// Once every IFD is read: fills in what also depends on the raw image's IFD.
void finish(ExifData &data);
}  // namespace makernote::olympus

namespace tiff {
struct ifd_entry;
}  // namespace tiff

namespace makernote::panasonic {
/// One entry of IFD0 of an RW2: true if it is one of Panasonic's that is read.
ParseResult<bool> parse_rw2_ifd0_entry(Reader &r, ExifData &data, const tiff::ifd_entry &entry);
/// Once every IFD is read: the white balances and the lens correction.
void finish(ExifData &data);
}  // namespace makernote::panasonic
namespace makernote::fujifilm {
/// The maker note: "FUJIFILM", then the offset of its IFD; offsets are relative to its start.
std::optional<ParseError> parse_makernote(Reader &r, ExifData &data);
}  // namespace makernote::fujifilm

namespace fujifilm {
/// A RAF file (`r` reads all of it): the EXIF of its embedded JPEG, then its own
/// blocks (the RAF directory and the FujiIFD), then the vendor-neutral fields from all of it.
std::optional<ParseError> read_raf(Reader &r, ExifData &data);
}  // namespace fujifilm

}  // namespace nexif
