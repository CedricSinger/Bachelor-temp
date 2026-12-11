#include "sr/binary_io.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>

namespace sr::bin {

    namespace {

        constexpr char kMagic[8] = {'S', 'R', 'D', 'A', 'T', 'A', '0', '1'};
        constexpr size_t kNameLen = 32;                                         // max. 31 Zeichen + Null
        constexpr uint64_t kAlign = 64;                                         // Cache-Zeile
        constexpr uint64_t kChunk = 64ull << 20;                                // Blockgröße

        // Tabelleneintrag wie in der Datei
        struct RawEntry {
            char name[kNameLen];
            uint64_t offset;
            uint64_t bytes;
            uint32_t elem_size;
            uint32_t reserved;
        };
        static_assert(sizeof(RawEntry) == 56);

        struct FileCloser {
            void operator()(std::FILE* f) const { if (f) std::fclose(f); }
        };
        using File = std::unique_ptr<std::FILE, FileCloser>;

        // 64-Bit-Seek (fseek unter Windows nur 32 Bit)
        int seek64(std::FILE* f, uint64_t pos) {
#if defined(_WIN32)
            return _fseeki64(f, static_cast<long long>(pos), SEEK_SET);
#else
            return fseeko(f, static_cast<off_t>(pos), SEEK_SET);
#endif
        }

        uint64_t align_up(uint64_t x) { return (x + kAlign - 1) / kAlign * kAlign; }

    }  // namespace

    void Writer::add_raw(const std::string& name, const void* data, uint64_t bytes, uint32_t elem_size) {
        if (name.empty() || name.size() >= kNameLen)
            throw std::invalid_argument("binary_io: invalid section name '" + name + "'");
        // Doppelte Namen verbieten
        for (const auto& s : sections_)
            if (s.name == name) throw std::invalid_argument("binary_io: duplicate section '" + name + "'");
        sections_.push_back({name, data, bytes, elem_size});
    }

    std::vector<SectionInfo> Writer::write(const std::string& path) const {
        File f(std::fopen(path.c_str(), "wb"));
        if (!f) throw std::runtime_error("binary_io: cannot open '" + path + "' for writing");

        // 1. Offsets berechnen
        std::vector<RawEntry> table(sections_.size());
        std::vector<SectionInfo> info(sections_.size());
        uint64_t pos = align_up(8 + 4 + 4 + table.size() * sizeof(RawEntry));
        for (size_t i = 0; i < sections_.size(); ++i) {
            RawEntry& e = table[i];
            std::memset(&e, 0, sizeof(e));
            std::memcpy(e.name, sections_[i].name.data(), sections_[i].name.size());
            e.offset = pos;
            e.bytes = sections_[i].bytes;
            e.elem_size = sections_[i].elem_size;
            info[i] = {sections_[i].name, pos, e.bytes, e.elem_size};
            pos = align_up(pos + e.bytes);
        }

        // 2. Kopf und Tabelle
        const uint32_t version = kFormatVersion;
        const uint32_t count = static_cast<uint32_t>(table.size());
        bool ok = std::fwrite(kMagic, 1, 8, f.get()) == 8 &&
                  std::fwrite(&version, 4, 1, f.get()) == 1 &&
                  std::fwrite(&count, 4, 1, f.get()) == 1 &&
                  (table.empty() || std::fwrite(table.data(), sizeof(RawEntry), table.size(), f.get()) == table.size());
        // 3. Daten in Blöcken (große fwrite unter MinGW unzuverlässig)
        for (size_t i = 0; ok && i < sections_.size(); ++i) {
            ok = seek64(f.get(), table[i].offset) == 0;
            const char* p = static_cast<const char*>(sections_[i].data);
            for (uint64_t done = 0; ok && done < table[i].bytes; done += kChunk) {
                const size_t n = static_cast<size_t>(std::min(kChunk, table[i].bytes - done));
                ok = std::fwrite(p + done, 1, n, f.get()) == n;
            }
        }
        // Auf Vielfaches von 64 auffüllen
        if (ok) {
            const uint64_t end = pos;
            ok = seek64(f.get(), end - 1) == 0 && std::fputc(0, f.get()) != EOF;
        }
        if (!ok || std::fflush(f.get()) != 0) throw std::runtime_error("binary_io: write error on '" + path + "'");
        return info;
    }

    Reader::Reader(const std::string& path) : path_(path) {
        File f(std::fopen(path.c_str(), "rb"));
        if (!f) throw std::runtime_error("binary_io: cannot open '" + path + "'");
        char magic[8];
        uint32_t count = 0;
        if (std::fread(magic, 1, 8, f.get()) != 8 || std::memcmp(magic, kMagic, 8) != 0)
            throw std::runtime_error("binary_io: '" + path + "' is not a dataset file");
        if (std::fread(&version_, 4, 1, f.get()) != 1 || std::fread(&count, 4, 1, f.get()) != 1)
            throw std::runtime_error("binary_io: truncated header in '" + path + "'");
        if (version_ != kFormatVersion)
            throw std::runtime_error("binary_io: unsupported format version " + std::to_string(version_));
        std::vector<RawEntry> table(count);
        if (count && std::fread(table.data(), sizeof(RawEntry), count, f.get()) != count)
            throw std::runtime_error("binary_io: truncated section table in '" + path + "'");
        for (const auto& e : table) {
            std::string name(e.name, strnlen(e.name, kNameLen));
            sections_.push_back({name, e.offset, e.bytes, e.elem_size});
        }
    }

    const SectionInfo* Reader::find(const std::string& name) const {
        for (const auto& s : sections_)
            if (s.name == name) return &s;
        return nullptr;
    }

    const SectionInfo& Reader::require(const std::string& name, uint32_t elem_size) const {
        const SectionInfo* s = find(name);
        if (!s) throw std::runtime_error("binary_io: missing section '" + name + "' in '" + path_ + "'");
        if (s->elem_size != elem_size)
            throw std::runtime_error("binary_io: section '" + name + "' has element size " +
                                     std::to_string(s->elem_size) + ", expected " + std::to_string(elem_size));
        return *s;
    }

    // In Blöcken lesen
    void Reader::read_raw(const SectionInfo& s, void* dst) const {
        File f(std::fopen(path_.c_str(), "rb"));
        if (!f || seek64(f.get(), s.offset) != 0)
            throw std::runtime_error("binary_io: cannot seek in '" + path_ + "'");
        char* p = static_cast<char*>(dst);
        for (uint64_t done = 0; done < s.bytes; done += kChunk) {
            const size_t n = static_cast<size_t>(std::min(kChunk, s.bytes - done));
            if (std::fread(p + done, 1, n, f.get()) != n)
                throw std::runtime_error("binary_io: truncated section '" + s.name + "'");
        }
    }

    std::string Reader::read_text(const std::string& name) const {
        const SectionInfo& s = require(name, 1);
        std::string text(s.bytes, '\0');
        read_raw(s, text.data());
        return text;
    }

}  // namespace sr::bin
