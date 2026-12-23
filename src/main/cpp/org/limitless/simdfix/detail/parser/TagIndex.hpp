//
// Created by Fredrik Dahlberg on 2026-12-23.
//

#ifndef SIMD_FIX_TAG_INDEX_HPP
#define SIMD_FIX_TAG_INDEX_HPP

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>

#include "org/limitless/simdfix/detail/Tokens.hpp"
#include "org/limitless/simdfix/detail/simd/LinearSearch.hpp"

namespace org::limitless::simdfix::detail::parser {

/**
 * Where a message's fields are: the index of the first token with each of the
 * given tags. build() finds them all in one pass over the message's tags,
 * where a search per tag would read them once for every field.
 * @tparam Tags tag numbers to index; one may be listed more than once
 */
template <uint16_t... Tags>
class TagIndex
{
private:
    // Tags below this are looked up in a table of one byte per tag; the few that
    // may lie above it, such as user-defined ones, are searched for one at a time.
    static constexpr uint32_t TableLimit = 2048;
    static constexpr std::array<uint16_t, sizeof...(Tags)> TagList{Tags...};
    static_assert(sizeof...(Tags) < std::numeric_limits<uint8_t>::max(), "too many fields in one message");

    // The table ends with the largest tag it holds, then one entry for all tags beyond.
    static constexpr uint32_t TableEnd = []
    {
        uint32_t end = 0;
        for (const uint32_t tag : TagList)
        {
            end = tag < TableLimit ? std::max(end, tag + 1) : end;
        }
        return end;
    }();

    /**
     * @param tag one of Tags
     * @return the slot in m_indices for tag; slot 0 is for tags that are not in Tags
     */
    [[nodiscard]] static constexpr uint8_t slotOf(const uint16_t tag)
    {
        for (std::size_t i = 0; i < TagList.size(); ++i)
        {
            if (TagList[i] == tag)
            {
                return static_cast<uint8_t>(i + 1);
            }
        }
        return 0;
    }

    static constexpr auto Slots = []
    {
        std::array<uint8_t, TableEnd + 1> slots{};
        for (const auto tag : TagList)
        {
            if (tag < TableLimit)
            {
                slots[tag] = slotOf(tag);
            }
        }
        return slots;
    }();

    std::array<int16_t, sizeof...(Tags) + 1> m_indices;

public:
    TagIndex()
    {
        m_indices.fill(-1);
    }

    /**
     * Finds the first token with each of Tags. Tags that are absent keep what
     * they had, -1 at first, so one index serves one message.
     * @param tags the message's tag numbers
     * @param size number of valid tags
     */
    void build(const TagSpan tags, const int32_t size)
    {
        // Backwards, so that the first of several tokens with one tag is stored last.
        for (int32_t i = size - 1; i >= 0; --i)
        {
            m_indices[Slots[std::min<uint32_t>(tags[i], TableEnd)]] = static_cast<int16_t>(i);
        }
        ([&]
        {
            if constexpr (Tags >= TableLimit)
            {
                m_indices[slotOf(Tags)] = static_cast<int16_t>(simd::find(tags.data(), size, Tags));
            }
        }(), ...);
    }

    /**
     * @tparam Tag one of Tags
     * @return index of the first token with Tag, or -1 if there is none
     */
    template <uint16_t Tag>
    [[nodiscard]] int16_t at() const
    {
        static_assert(slotOf(Tag) != 0, "Tag is not indexed");
        return m_indices[slotOf(Tag)];
    }
};

}

#endif //SIMD_FIX_TAG_INDEX_HPP
