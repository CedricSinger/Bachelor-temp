#pragma once
// Tag-Dictionary: jeder verschiedene String bekommt eine ID (Zeichen in Arena-Blöcken)

#include <cstdint>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace sr::prep {

    class StringDict {
    public:
        uint32_t intern(std::string_view s);                                // unbekannt -> nächste ID
        std::string_view at(uint32_t id) const { return strings_[id]; }
        size_t size() const { return strings_.size(); }
        uint64_t char_bytes() const { return chars_; }

        // Hashtabelle freigeben nach dem Einlesen
        void release_lookup() { std::unordered_map<std::string_view, uint32_t>().swap(map_); }

        // Ausgabe als CSR
        void export_to(std::vector<uint32_t>& head, std::vector<char>& chars) const;

    private:
        static constexpr size_t kBlock = 4u << 20;
        std::vector<std::unique_ptr<char[]>> blocks_;
        size_t block_used_ = kBlock;
        uint64_t chars_ = 0;
        std::vector<std::string_view> strings_;
        std::unordered_map<std::string_view, uint32_t> map_;    // nur beim Einlesen
    };

}  // namespace sr::prep
