#include "string_dict.hpp"

#include <cstring>
#include <stdexcept>

namespace sr::prep {

    uint32_t StringDict::intern(std::string_view s) {
        if (auto it = map_.find(s); it != map_.end()) return it->second;

        // Zeichen in Arena (Adressen bleiben stabil)
        char* dst;
        if (s.size() > kBlock) {
            blocks_.push_back(std::make_unique<char[]>(s.size()));
            dst = blocks_.back().get();
            block_used_ = kBlock;
        } else {
            if (block_used_ + s.size() > kBlock) {
                blocks_.push_back(std::make_unique<char[]>(kBlock));
                block_used_ = 0;
            }
            dst = blocks_.back().get() + block_used_;
            block_used_ += s.size();
        }
        if (!s.empty()) std::memcpy(dst, s.data(), s.size());
        const std::string_view stored(dst, s.size());

        const uint32_t id = static_cast<uint32_t>(strings_.size());
        strings_.push_back(stored);
        map_.emplace(stored, id);
        chars_ += s.size();
        return id;
    }

    void StringDict::export_to(std::vector<uint32_t>& head, std::vector<char>& chars) const {
        if (chars_ >= 0xffffffffull) throw std::runtime_error("string dictionary exceeds 4 GB");
        head.assign(strings_.size() + 1, 0);
        chars.clear();
        chars.reserve(chars_);
        for (size_t i = 0; i < strings_.size(); ++i) {
            head[i] = static_cast<uint32_t>(chars.size());
            chars.insert(chars.end(), strings_[i].begin(), strings_[i].end());
        }
        head[strings_.size()] = static_cast<uint32_t>(chars.size());
    }

}  // namespace sr::prep
