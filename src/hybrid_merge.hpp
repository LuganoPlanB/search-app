#pragma once

#include <planb/search.h>

#include <compare>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace planb::hybrid {

struct SourceIdentity {
    uint64_t scope = 0;
    uint64_t low = 0;
    uint64_t high = 0;
    auto operator<=>(const SourceIdentity &) const = default;
};

struct Occurrence {
    uint64_t root_id;
    uint64_t generation;
    std::u16string path; // Reversible, root-relative ffssw path.
    SourceIdentity identity;
    std::u16string absolute_path; // Canonical outer path in the same encoding.
    std::optional<SourceIdentity> cross_root_identity; // Adapter's comparable component, if different.
    auto operator<=>(const Occurrence &) const = default;
};

struct HitKey {
    std::u16string absolute_path;
    SourceIdentity identity;
    // Both strings are empty for the physical row. Nested rows retain both.
    std::string member_url;
    std::string member_path;
    auto operator<=>(const HitKey &) const = default;
};

struct ContentMatch {
    std::string url;
    std::string ipath;
    std::string mime_type;
    std::string title;
    std::string filename;
    std::string passage;
    uint32_t location_kind = PLANB_SEARCH_CONTENT_LOCATION_UNKNOWN;
    uint32_t location = 0;
    auto operator<=>(const ContentMatch &) const = default;
};

inline constexpr uint32_t filename_source = 1;
inline constexpr uint32_t content_source = 2;

[[nodiscard]] bool literal_filename_query(uint32_t flags) noexcept;
[[nodiscard]] bool exact_filename_match(std::u16string_view name, std::u16string_view term,
    uint32_t flags);

struct Hit {
    Occurrence occurrence;
    std::u16string basename;
    uint32_t kind;
    uint32_t rank; // Stable, one-based ordinal assigned by the adapter.
    std::optional<ContentMatch> content; // Absent for ffssw filename hits.
};

struct Row {
    uint64_t anchor;
    Occurrence occurrence; // Lowest root ID that supplied this occurrence.
    std::u16string basename;
    uint32_t kind;
    bool exact_filename = false;
    uint32_t filename_rank = 0;
    uint32_t content_rank = 0;
    std::optional<ContentMatch> content;

    [[nodiscard]] uint32_t sources() const noexcept {
        return (filename_rank ? filename_source : 0) | (content_rank ? content_source : 0);
    }
};

class Merger {
public:
    using Rows = std::map<HitKey, Row>;
    using Entry = Rows::value_type;

    struct Update {
        const Entry *entry;
        bool inserted;
    };

    Merger(std::u16string term, uint32_t filename_flags);

    // Providers resolve hits to their pinned inventory before feeding this
    // merger. One query accepts only one generation for each root opening.
    [[nodiscard]] std::optional<Update> offer(Hit hit);
    [[nodiscard]] std::vector<const Entry *> ordered() const;

private:
    std::u16string term_;
    uint32_t filename_flags_;
    std::map<uint64_t, uint64_t> root_generations_;
    Rows rows_;
    uint64_t next_anchor_ = 1;
};

} // namespace planb::hybrid
