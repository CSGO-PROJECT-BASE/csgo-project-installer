// Unpacks gzip data in memory, used for the update list.

#pragma once

#include <string>

namespace csi {

// Unpacks a .gz file to out_path. Returns "" on success, otherwise what went
// wrong in plain words (and out_path is removed). With `sha256`, the
// unpacked file's SHA-256 is worked out as it is written, so it does not have
// to be read back from the drive ("" if that could not be done).
std::string gunzip_file(const std::string& gz_path, const std::string& out_path, std::string* sha256 = nullptr);

}  // namespace csi
