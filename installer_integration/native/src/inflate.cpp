// Unpacks the .gz update files. Windows has no built-in gzip reader, so this
// is a small, complete inflate (RFC 1951) in the style of zlib's own
// reference decoder "puff" by Mark Adler: stored, fixed and dynamic Huffman
// blocks. The input is mapped into memory; the output streams to disk
// through a buffer that always keeps the last 32 KB for back-references.
#include "inflate.hpp"

#include "util.hpp"

#include <cstring>
#include <vector>

namespace csi {

namespace {

constexpr int kMaxBits = 15;
constexpr size_t kWindow = 32768;
constexpr size_t kFlushAt = 4 * 1024 * 1024;

struct Huffman {
    short count[kMaxBits + 1];
    short symbol[288];
};

class Inflater {
public:
    Inflater(const unsigned char* in, size_t size, HANDLE out, Sha256Stream* hasher = nullptr)
        : in_(in), size_(size), out_file_(out), hasher_(hasher)
    {
        out_.reserve(kFlushAt + kWindow + 300);
    }

    size_t position() const { return pos_; }
    unsigned long long total_out() const { return written_ + out_.size(); }

    // Returns "" on success, or what went wrong.
    std::string run()
    {
        int last = 0;
        do {
            last = bits(1);
            const int type = bits(2);
            if (error_) {
                return "the file ended early";
            }
            std::string result;
            if (type == 0) {
                result = stored();
            } else if (type == 1) {
                result = fixed();
            } else if (type == 2) {
                result = dynamic();
            } else {
                result = "an unknown block type";
            }
            if (!result.empty()) {
                return result;
            }
        } while (!last);
        return flush(true) ? std::string() : "the unpacked file could not be written";
    }

    // Byte-align after the deflate stream (for the gzip trailer).
    void align() { bit_count_ = 0; bit_buffer_ = 0; }

private:
    const unsigned char* in_;
    size_t size_;
    size_t pos_ = 0;
    unsigned bit_buffer_ = 0;
    int bit_count_ = 0;
    bool error_ = false;
    HANDLE out_file_;
    Sha256Stream* hasher_;  // sees every byte written, once, in order
    std::vector<unsigned char> out_;
    unsigned long long written_ = 0;

    int bits(int need)
    {
        long value = bit_buffer_;
        while (bit_count_ < need) {
            if (pos_ >= size_) {
                error_ = true;
                return 0;
            }
            value |= static_cast<long>(in_[pos_++]) << bit_count_;
            bit_count_ += 8;
        }
        bit_buffer_ = static_cast<unsigned>(value >> need);
        bit_count_ -= need;
        return static_cast<int>(value & ((1L << need) - 1));
    }

    bool flush(bool all)
    {
        const size_t keep = all ? 0 : kWindow;
        if (out_.size() <= keep) {
            return true;
        }
        const size_t count = out_.size() - keep;
        DWORD done = 0;
        if (!WriteFile(out_file_, out_.data(), static_cast<DWORD>(count), &done, nullptr) || done != count) {
            return false;
        }
        if (hasher_) {
            hasher_->update(out_.data(), count);
        }
        written_ += count;
        std::memmove(out_.data(), out_.data() + count, keep);
        out_.resize(keep);
        return true;
    }

    bool put(unsigned char byte)
    {
        out_.push_back(byte);
        if (out_.size() >= kFlushAt + kWindow) {
            return flush(false);
        }
        return true;
    }

    std::string stored()
    {
        bit_buffer_ = 0;
        bit_count_ = 0;
        if (pos_ + 4 > size_) {
            return "the file ended early";
        }
        unsigned length = in_[pos_] | (in_[pos_ + 1] << 8);
        const unsigned check = in_[pos_ + 2] | (in_[pos_ + 3] << 8);
        pos_ += 4;
        if (length != (~check & 0xffff)) {
            return "a damaged stored block";
        }
        if (pos_ + length > size_) {
            return "the file ended early";
        }
        while (length--) {
            if (!put(in_[pos_++])) {
                return "the unpacked file could not be written";
            }
        }
        return std::string();
    }

    int decode(const Huffman& h)
    {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len <= kMaxBits; ++len) {
            code |= bits(1);
            if (error_) {
                return -1;
            }
            const int count = h.count[len];
            if (code - count < first) {
                return h.symbol[index + (code - first)];
            }
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        return -2;  // ran out of codes
    }

    static int construct(Huffman& h, const short* length, int n)
    {
        std::memset(h.count, 0, sizeof(h.count));
        for (int symbol = 0; symbol < n; ++symbol) {
            h.count[length[symbol]]++;
        }
        if (h.count[0] == n) {
            return 0;
        }
        int left = 1;
        for (int len = 1; len <= kMaxBits; ++len) {
            left <<= 1;
            left -= h.count[len];
            if (left < 0) {
                return left;
            }
        }
        short offs[kMaxBits + 1];
        offs[1] = 0;
        for (int len = 1; len < kMaxBits; ++len) {
            offs[len + 1] = static_cast<short>(offs[len] + h.count[len]);
        }
        for (int symbol = 0; symbol < n; ++symbol) {
            if (length[symbol] != 0) {
                h.symbol[offs[length[symbol]]++] = static_cast<short>(symbol);
            }
        }
        return left;
    }

    std::string codes(const Huffman& lencode, const Huffman& distcode)
    {
        static const short lbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
        static const short lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
                                       3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        static const short dbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129,
                                        193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097,
                                        6145, 8193, 12289, 16385, 24577};
        static const short dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
                                       6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
        while (true) {
            int symbol = decode(lencode);
            if (symbol < 0) {
                return symbol == -1 ? "the file ended early" : "damaged compressed data";
            }
            if (symbol < 256) {
                if (!put(static_cast<unsigned char>(symbol))) {
                    return "the unpacked file could not be written";
                }
            } else if (symbol == 256) {
                return std::string();
            } else {
                symbol -= 257;
                if (symbol >= 29) {
                    return "damaged compressed data";
                }
                const int len = lbase[symbol] + bits(lext[symbol]);
                const int dsym = decode(distcode);
                if (dsym < 0 || dsym >= 30) {
                    return "damaged compressed data";
                }
                const size_t dist = static_cast<size_t>(dbase[dsym] + bits(dext[dsym]));
                if (error_) {
                    return "the file ended early";
                }
                if (dist > out_.size()) {
                    return "damaged compressed data (distance too far back)";
                }
                for (int i = 0; i < len; ++i) {
                    const unsigned char byte = out_[out_.size() - dist];
                    if (!put(byte)) {
                        return "the unpacked file could not be written";
                    }
                }
            }
        }
    }

    std::string fixed()
    {
        // Built once; a function-local static is initialised thread-safely,
        // and several update files are unpacked at the same time.
        struct Fixed {
            Huffman lencode, distcode;
            Fixed()
            {
                short lengths[288];
                int symbol = 0;
                for (; symbol < 144; ++symbol) lengths[symbol] = 8;
                for (; symbol < 256; ++symbol) lengths[symbol] = 9;
                for (; symbol < 280; ++symbol) lengths[symbol] = 7;
                for (; symbol < 288; ++symbol) lengths[symbol] = 8;
                construct(lencode, lengths, 288);
                for (symbol = 0; symbol < 30; ++symbol) lengths[symbol] = 5;
                construct(distcode, lengths, 30);
            }
        };
        static const Fixed tables;
        return codes(tables.lencode, tables.distcode);
    }

    std::string dynamic()
    {
        static const short order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        short lengths[320];
        const int nlen = bits(5) + 257;
        const int ndist = bits(5) + 1;
        const int ncode = bits(4) + 4;
        if (error_) {
            return "the file ended early";
        }
        if (nlen > 286 || ndist > 30) {
            return "damaged compressed data (bad counts)";
        }
        int index = 0;
        for (; index < ncode; ++index) {
            lengths[order[index]] = static_cast<short>(bits(3));
        }
        for (; index < 19; ++index) {
            lengths[order[index]] = 0;
        }
        Huffman lencode, distcode;
        if (construct(lencode, lengths, 19) != 0) {
            return "damaged compressed data (bad code lengths)";
        }
        index = 0;
        while (index < nlen + ndist) {
            int symbol = decode(lencode);
            if (symbol < 0) {
                return "damaged compressed data";
            }
            if (symbol < 16) {
                lengths[index++] = static_cast<short>(symbol);
            } else {
                int len = 0;
                if (symbol == 16) {
                    if (index == 0) {
                        return "damaged compressed data (repeat with no length)";
                    }
                    len = lengths[index - 1];
                    symbol = 3 + bits(2);
                } else if (symbol == 17) {
                    symbol = 3 + bits(3);
                } else {
                    symbol = 11 + bits(7);
                }
                if (index + symbol > nlen + ndist) {
                    return "damaged compressed data (too many lengths)";
                }
                while (symbol--) {
                    lengths[index++] = static_cast<short>(len);
                }
            }
        }
        if (error_) {
            return "the file ended early";
        }
        if (lengths[256] == 0) {
            return "damaged compressed data (no end code)";
        }
        const int err = construct(lencode, lengths, nlen);
        if (err < 0 || (err > 0 && nlen - lencode.count[0] != 1)) {
            return "damaged compressed data (bad literal codes)";
        }
        const int derr = construct(distcode, lengths + nlen, ndist);
        if (derr < 0 || (derr > 0 && ndist - distcode.count[0] != 1)) {
            return "damaged compressed data (bad distance codes)";
        }
        return codes(lencode, distcode);
    }
};

}  // namespace

// Unpacks a .gz file to out_path. Returns "" on success, otherwise what went
// wrong in plain words (and out_path is removed).
std::string gunzip_file(const std::string& gz_path, const std::string& out_path, std::string* sha256)
{
    if (sha256) {
        sha256->clear();
    }
    Sha256Stream hasher;
    HANDLE in = CreateFileW(widen(gz_path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
    if (in == INVALID_HANDLE_VALUE) {
        return "the downloaded file could not be opened";
    }
    LARGE_INTEGER size;
    GetFileSizeEx(in, &size);
    // Never write into a file that is there already: after a power cut it can be
    // a second name for a file of Steam's (csgo_from_steam.hpp).
    remove_file(out_path);
    HANDLE out = CreateFileW(widen(out_path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) {
        CloseHandle(in);
        return "the file could not be created: " + windows_error(GetLastError());
    }
    std::string result;
    if (size.QuadPart == 0) {
        result = "the downloaded file is empty";
    } else {
        HANDLE mapping = CreateFileMappingW(in, nullptr, PAGE_READONLY, 0, 0, nullptr);
        const unsigned char* data =
            mapping ? static_cast<const unsigned char*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0)) : nullptr;
        if (!data) {
            result = "the downloaded file could not be read";
        } else {
            const size_t total = static_cast<size_t>(size.QuadPart);
            size_t pos = 0;
            bool any = false;
            // One or more gzip members, one after another.
            while (pos + 18 <= total && data[pos] == 0x1f && data[pos + 1] == 0x8b) {
                if (data[pos + 2] != 8) {
                    result = "not a gzip file this installer can read";
                    break;
                }
                const unsigned char flags = data[pos + 3];
                size_t p = pos + 10;
                if (flags & 4) {  // FEXTRA
                    if (p + 2 > total) { result = "the file ended early"; break; }
                    p += 2 + (data[p] | (data[p + 1] << 8));
                }
                if (flags & 8) { while (p < total && data[p]) ++p; ++p; }   // FNAME
                if (flags & 16) { while (p < total && data[p]) ++p; ++p; }  // FCOMMENT
                if (flags & 2) { p += 2; }                                  // FHCRC
                if (p >= total) { result = "the file ended early"; break; }
                Inflater inflater(data + p, total - p, out, sha256 ? &hasher : nullptr);
                result = inflater.run();
                if (!result.empty()) {
                    break;
                }
                any = true;
                pos = p + inflater.position() + 8;  // CRC32 and size trailer
            }
            if (result.empty() && !any) {
                result = "not a gzip file";
            }
            UnmapViewOfFile(data);
        }
        if (mapping) {
            CloseHandle(mapping);
        }
    }
    CloseHandle(out);
    CloseHandle(in);
    if (!result.empty()) {
        remove_file(out_path);
    } else if (sha256) {
        *sha256 = hasher.finish();
    }
    return result;
}

}  // namespace csi
