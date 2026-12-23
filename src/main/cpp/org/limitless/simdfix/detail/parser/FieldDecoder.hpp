//
// Created by Fredrik Dahlberg on 2026-06-05.
//

#ifndef SIMD_FIX_FIELD_DECODER_HPP
#define SIMD_FIX_FIELD_DECODER_HPP

#include <array>
#include "org/limitless/simdfix/detail/Expected.hpp"
#include <span>
#include <chrono>
#include <limits>
#include <utility>

#include "org/limitless/simdfix/detail/Tokens.hpp"
#include "org/limitless/simdfix/detail/parser/TagIndex.hpp"
#include "org/limitless/simdfix/detail/simd/LinearSearch.hpp"
#include "org/limitless/simdfix/utils/Conversions.hpp"

namespace org::limitless::simdfix::detail::parser {

/**
 * Field-level access to a decoded FIX message: the raw byte buffer, the
 * Field[] array produced by the SIMD tokenizer, and a parallel tag array
 * used for fast lookup. Provides tag lookup (linear and SIMD-accelerated),
 * typed field accessors, and repeating-group scope tracking. Non-owning:
 * all spans must remain valid for the lifetime of use.
 */
class FieldDecoder
{
public:
    FieldDecoder() = default;

    /**
     * Constructs a decoder over an already-tokenized message.
     * @param data raw message bytes
     * @param fields token array produced by the tokenizer
     * @param tags tag numbers, parallel to fields
     * @param size number of valid fields/tags
     */
    FieldDecoder(const Buffer data, FieldSpan const fields, TagSpan const tags, const int32_t size) :
        m_data{data}, m_fields{fields}, m_tags{tags}, m_size{size}
    {
    }

    /**
     * Rebinds the decoder to a new tokenized message, resetting any group
     * scope from a previous message.
     * @param data raw message bytes
     * @param fields token array produced by the tokenizer
     * @param tags tag numbers, parallel to fields
     * @param size number of valid fields/tags
     */
    void wrap(const Buffer data,
              const std::span<Field> fields,
              const std::span<uint16_t> tags,
              const int32_t size)
    {
        m_data = data;
        m_fields = fields;
        m_tags = tags;
        m_size = size;
        m_scopeDepth = 0;
    }

    /**
     * Linear scan for the first token with the given tag within [offset, end).
     * @param offset starting index
     * @param tag tag number to find
     * @param end exclusive upper bound on the search
     * @return pointer to the matching token, or to m_fields[end] if not found
     */
    [[nodiscard]] Field* find(int32_t offset, const uint16_t tag, const int32_t end)
    {
        while (offset < end && m_tags[offset] != tag)
        {
            ++offset;
        }
        return m_fields.data() + offset;
    }

    /**
     * Linear scan for the first token with the given tag, starting at offset
     * and searching to the end of the message.
     * @param offset starting index
     * @param tag tag number to find
     * @return pointer to the matching token, or to m_fields[m_size] if not found
     */
    [[nodiscard]] Field* find(const int32_t offset, const uint16_t tag)
    {
        return find(offset, tag, m_size);
    }

    /**
     * SIMD search for the first token with the given tag across the whole
     * message.
     * @param tag tag number to find
     * @return pointer to the matching token, or nullptr if not found
     */
    [[nodiscard]] Field* nextField(const uint32_t tag)
    {
        return const_cast<Field*>(std::as_const(*this).nextField(tag));
    }

    /**
     * SIMD search for the first token with the given tag across the whole
     * message.
     * @param tag tag number to find
     * @return pointer to the matching token, or nullptr if not found
     */
    [[nodiscard]] const Field* nextField(const uint32_t tag) const
    {
        const auto index = simd::find(m_tags.data(), m_size, static_cast<uint16_t>(tag));
        return index >= 0 ? &m_fields[index] : nullptr;
    }

    /**
     * Parses up to MaxUint32Digits (10) ASCII digits as an unsigned integer, using SWAR
     * digit parsing where possible. asciiToUint64's SWAR fast path only ever reads and
     * parses the first 8 bytes of what it is given — a field longer than that is split
     * into a leading chunk (the digits beyond the last 8) plus a trailing 8-digit SWAR
     * chunk, composed via the scale()-accumulator overload. The trailing chunk reads
     * exactly the field's own last 8 bytes, so it needs no padding margin from the
     * surrounding buffer, unlike the direct single-chunk path used for length <= 8.
     * @param digits ASCII digits to parse, 1-10 of them
     * @param length number of digits at `digits`
     * @param padded true if digits has at least sizeof(uint64_t) safely readable bytes
     *               (only consulted for the length <= 8 fast path)
     * @return parsed value
     */
    [[nodiscard]] static uint64_t parseUnsignedDigits(const uint8_t* digits, const uint32_t length,
                                                       const bool padded)
    {
        if (length <= 8)
        {
            return utils::asciiToUint64(0, digits, length, padded);
        }
        const uint32_t head = length - 8;
        const uint64_t high = utils::asciiToUint64(digits, head, false);
        return utils::asciiToUint64(high, digits + head, 8, true);
    }

    /**
     * Parses the ASCII digits of a token as an unsigned 32-bit integer using
     * SWAR digit parsing. Validates length and digit content.
     * @param field field whose bytes are the digits to convert
     * @return parsed value, or InvalidLength/InvalidValue on bad input
     */
    [[nodiscard]] Uint32Result convertToUint32(const Field* field) const
    {
        if (field->m_length == 0 || field->m_length > utils::MaxUint32Digits)
        {
            return unexpected{Result::InvalidLength};
        }
        const auto* digits = m_data.data() + field->m_position;
        const uint32_t end = field->m_position + field->m_length;
        if (field->m_length <= sizeof(uint64_t) && end >= sizeof(uint64_t)) [[likely]]
        {
            uint32_t value;
            if (!utils::parseDigits(m_data.data() + end, field->m_length, value))
            {
                return unexpected{Result::InvalidValue};
            }
            return value;
        }
        if (!utils::isDigits(digits, field->m_length))
        {
            return unexpected{Result::InvalidValue};
        }
        const auto padded = m_data.size() >= field->m_position + sizeof(uint64_t);
        const uint64_t value = parseUnsignedDigits(digits, field->m_length, padded);
        // A digit count within MaxUint32Digits doesn't guarantee the value itself fits —
        // e.g. 10 digits reaches up to 9999999999, well past UINT32_MAX. Caught here rather
        // than left to the truncating cast below, which would silently wrap instead.
        if (value > std::numeric_limits<uint32_t>::max())
        {
            return unexpected{Result::InvalidValue};
        }
        return static_cast<uint32_t>(value);
    }

    /**
     * Parses the ASCII digits of a token, with an optional leading '-', as a
     * signed 32-bit integer. Validates length and digit content.
     * @param field field whose bytes are the digits to convert
     * @return parsed value, or InvalidLength/InvalidValue on bad input
     */
    [[nodiscard]] Int32Result convertToInt32(const Field* field) const
    {
        if (field->m_length == 0 || field->m_length > utils::MaxInt32Chars)
        {
            return unexpected{Result::InvalidLength};
        }
        const auto* digits = m_data.data() + field->m_position;
        const uint32_t start = (digits[0] == '-') ? 1 : 0;
        if (field->m_length - start == 0 || !utils::isDigits(digits + start, field->m_length - start))
        {
            return unexpected{Result::InvalidValue};
        }
        // Bounds-checked by hand rather than through utils::asciiToInt32: that helper
        // truncates straight to int32_t, discarding the full magnitude a caller would need
        // to detect overflow (e.g. 11 digits reaches up to 99999999999, well past
        // INT32_MIN/MAX either sign).
        const uint64_t magnitude = parseUnsignedDigits(digits + start, field->m_length - start, false);
        if (start != 0)
        {
            if (magnitude > static_cast<uint64_t>(std::numeric_limits<int32_t>::max()) + 1)
            {
                return unexpected{Result::InvalidValue};
            }
            return static_cast<int32_t>(-static_cast<int64_t>(magnitude));
        }
        if (magnitude > static_cast<uint64_t>(std::numeric_limits<int32_t>::max()))
        {
            return unexpected{Result::InvalidValue};
        }
        return static_cast<int32_t>(magnitude);
    }

    /**
     * @param word 8 characters
     * @return the number of characters after the last '.', or 8 if there is none
     */
    [[nodiscard]] static uint32_t charsAfterPoint(uint64_t word)
    {
        // Exact in every byte, as nothing carries from one to the next; the usual
        // zero-byte test (see findByte) is exact only up to the first match.
        constexpr uint64_t Low7 = 0x7F7F7F7F7F7F7F7FULL;
        word ^= 0x2E2E2E2E2E2E2E2EULL;
        const uint64_t points = ~(((word & Low7) + Low7) | word | Low7);
        return static_cast<uint32_t>(std::countl_zero(points)) >> 3;
    }

    /**
     * Parses the ASCII digits of a token, with an optional leading '-' and an
     * optional decimal point, as a FixedDecimal. Validates length and content.
     * Handles values with at most 8 digits on each side of the point here, as
     * nearly all prices and quantities have, and leaves others to convertToLongDecimal.
     * @param field field whose bytes are the digits to convert
     * @return parsed value, or InvalidLength/InvalidValue on bad input
     */
    [[nodiscard]] FixedDecimalResult convertToFixedDecimal(const Field* field) const
    {
        constexpr uint32_t WordSize = sizeof(uint64_t);
        constexpr uint32_t MaxShortLength = 2 * WordSize + 1;
        constexpr uint64_t Scale = utils::PowersOf10_64[WordSize]; // FixedDecimal's
        const auto* data = m_data.data() + field->m_position;
        const auto* end = data + field->m_length;
        // Everything is read backwards from the end, as the start of the message is in front.
        if (field->m_length == 0 || field->m_length > MaxShortLength ||
            field->m_position + field->m_length < MaxShortLength) [[unlikely]]
        {
            return convertToLongDecimal(field);
        }
        const bool negative = data[0] == '-';
        const uint32_t length = field->m_length - (negative ? 1 : 0);

        uint64_t word;
        std::memcpy(&word, end - WordSize, WordSize);
        uint32_t fractionDigits = charsAfterPoint(word);
        if (fractionDigits == WordSize)
        {
            std::memcpy(&word, end - 2 * WordSize, WordSize);
            fractionDigits += charsAfterPoint(word);
        }

        uint64_t mantissa;
        if (fractionDigits >= length)
        {   // no point, or one in front of the value
            uint32_t whole;
            if (length == 0 || length > WordSize) [[unlikely]]
            {
                return convertToLongDecimal(field);
            }
            if (!utils::parseDigits(end, length, whole)) [[unlikely]]
            {
                return unexpected{Result::InvalidValue};
            }
            mantissa = whole * Scale;
        }
        else
        {
            const uint32_t wholeDigits = length - fractionDigits - 1;
            if (wholeDigits - 1 >= WordSize || fractionDigits - 1 >= WordSize) [[unlikely]]
            {   // none, or more than 8
                return convertToLongDecimal(field);
            }
            uint32_t whole;
            uint32_t fraction;
            const bool wholeValid = utils::parseDigits(end - fractionDigits - 1, wholeDigits, whole);
            const bool fractionValid = utils::parseDigits(end, fractionDigits, fraction);
            if (!wholeValid || !fractionValid) [[unlikely]]
            {
                return unexpected{Result::InvalidValue};
            }
            mantissa = whole * Scale + fraction * utils::PowersOf10_64[WordSize - fractionDigits];
        }
        const auto value = static_cast<int64_t>(mantissa);
        return utils::FixedDecimal{negative ? -value : value};
    }

    /**
     * convertToFixedDecimal for values of any length, digit by digit. Not inlined,
     * so that the common case does not save registers for it.
     * @param field field whose bytes are the digits to convert
     * @return parsed value, or InvalidLength/InvalidValue on bad input
     */
    [[nodiscard, gnu::noinline]] FixedDecimalResult convertToLongDecimal(const Field* field) const
    {
        if (field->m_length == 0 || field->m_length > utils::MaxDecimalChars)
        {
            return unexpected{Result::InvalidLength};
        }
        const auto* data = m_data.data() + field->m_position;
        const bool negative = data[0] == '-';
        int64_t mantissa = 0;
        int32_t exponent = 0;
        bool hasPoint = false;
        uint32_t digits = 0;  // since the start or the point
        for (uint32_t i = negative ? 1 : 0; i < field->m_length; ++i)
        {
            const uint8_t ch = data[i];
            if (ch == '.' && !hasPoint && digits != 0)
            {
                hasPoint = true;
                exponent = -static_cast<int32_t>(field->m_length - i - 1);
                digits = 0;
                continue;
            }
            if (ch < '0' || ch > '9')
            {
                return unexpected{Result::InvalidValue};
            }
            mantissa = mantissa * 10 + (ch - '0');
            ++digits;
        }
        if (digits == 0)
        {
            return unexpected{Result::InvalidValue};
        }
        return utils::FixedDecimal{negative ? -mantissa : mantissa, exponent};
    }

    /**
     * @param index token index
     * @return the token at index
     */
    [[nodiscard]] const Field& fieldAt(const uint32_t index) const
    {
        return m_fields[index];
    }

    /**
     * @param field pointer into m_fields
     * @return the index of field within m_fields
     */
    [[nodiscard]] int32_t indexOf(const Field* field) const
    {
        return static_cast<int32_t>(field - m_fields.data());
    }


    /**
     * @param position byte offset into the message
     * @return the raw byte at position
     */
    [[nodiscard]] uint8_t byteAt(const int32_t position) const
    {
        return m_data[position];
    }

    /**
     * @param position byte offset into the message
     * @param length number of bytes
     * @return a span over length raw bytes starting at position
     */
    [[nodiscard]] Buffer bufferAt(const uint32_t position, const uint32_t length) const
    {
        return m_data.subspan(position, length);
    }

    /**
     * A [begin, end) range of token/tag indices for one repeating-group
     * entry.
     */
    struct Scope
    {
        int32_t begin;
        int32_t end;
    };

    /**
     * @return the innermost active repeating-group scope, or the whole
     *         message [0, m_size) if no group scope is active
     */
    [[nodiscard]] Scope groupScope() const
    {
        return m_scopeDepth > 0 ? m_scopes[m_scopeDepth - 1] : Scope{0, m_size};
    }

    /**
     * Enters a repeating-group entry, restricting subsequent findIndex calls
     * with ParentType::Group to [begin, end) until truncateGroupScopes leaves it.
     * @param begin first token/tag index of the group entry
     * @param end exclusive last token/tag index of the group entry
     * @return false, with no scope entered, if group nesting would exceed MaxGroupDepth
     */
    [[nodiscard]] bool pushGroupScope(const int32_t begin, const int32_t end)
    {
        if (m_scopeDepth >= MaxGroupDepth) [[unlikely]]
        {
            return false;
        }
        m_scopes[m_scopeDepth++] = Scope{begin, end};
        return true;
    }

    /**
     * Leaves every repeating-group scope at or below the given nesting depth,
     * keeping the depth scopes that enclose it. A depth at or beyond the
     * current one leaves the scopes unchanged.
     * @param depth number of enclosing scopes to keep
     */
    void truncateGroupScopes(const int32_t depth)
    {
        if (depth < m_scopeDepth)
        {
            m_scopeDepth = depth < 0 ? 0 : depth;
        }
    }

    /**
     * @param depth nesting depth of a group, as passed to GroupDecoder::wrap
     * @return the scope of that group's current entry, or an empty scope if the
     *         group has no current entry
     */
    [[nodiscard]] Scope groupScopeAt(const int32_t depth) const
    {
        return depth >= 0 && depth < m_scopeDepth ? m_scopes[depth] : Scope{0, 0};
    }

    /**
     * SIMD search for Tag, restricted to a group entry's scope when Parent is
     * ParentType::Group, otherwise across the whole message.
     * @tparam Tag tag number to find
     * @tparam Parent context the tag is being looked up in
     * @param depth for ParentType::Group, the nesting depth of the group whose
     *        current entry to search; -1 searches the innermost active scope
     * @return token/tag index, or -1 if not found
     */
    template <int32_t Tag, RecordType Parent>
    [[nodiscard]] int32_t findIndex(const int32_t depth = -1) const
    {
        if constexpr (Parent == RecordType::Group)
        {
            const auto [begin, end] = depth < 0 ? groupScope() : groupScopeAt(depth);
            const auto index = simd::find(m_tags.data() + begin, end - begin, Tag);
            return index >= 0 ? begin + index : -1;
        }
        else
        {
            return simd::find(m_tags.data(), m_size, Tag);
        }
    }

    /**
     * Finds the message's fields for the getters that take a pre-found index.
     * @tparam Tags tag numbers to find
     * @param index receives the index of the first token with each tag
     */
    template <uint16_t... Tags>
    void indexTags(TagIndex<Tags...>& index) const
    {
        index.build(m_tags, m_size);
    }

    /**
     * The wire length of the token at a pre-found index, as tokenized (no conversion).
     * @param index token index (must be valid)
     * @return byte length of the field's value on the wire
     */
    [[nodiscard]] uint16_t lengthAt(const int16_t index) const
    {
        return m_fields[index].m_length;
    }

    /**
     * Converts the token at a pre-found index to the requested type.
     * @tparam T value type to convert to
     * @param index token index (must be valid)
     * @return converted value
     */
    template <typename T>
    [[nodiscard]] expected<T, Result> valueAt(const int16_t index) const
    {
        const auto& field = m_fields[index];
        if constexpr (std::is_same_v<T, std::string_view>)
        {
            return std::string_view{reinterpret_cast<const char*>(m_data.data() + field.m_position), field.m_length};
        }
        else if constexpr (std::is_same_v<T, std::uint32_t>)
        {
            return convertToUint32(&field);
        }
        else if constexpr (std::is_same_v<T, std::int32_t>)
        {
            return convertToInt32(&field);
        }
        else if constexpr (std::is_same_v<T, utils::FixedDecimal>)
        {
            return convertToFixedDecimal(&field);
        }
        else if constexpr (std::is_same_v<T, std::chrono::milliseconds>)
        {
            const auto ms = cachedTimestamp(m_data.data() + field.m_position, field.m_length);
            if (ms < 0)
            {
                return unexpected{Result::InvalidLength};
            }
            return std::chrono::milliseconds{ms};
        }
        else
        {
            static_assert(sizeof(T) == 0, "unsupported type for valueAt");
        }
    }

    /**
     * Converts the token at a pre-found index to milliseconds since midnight (UTCTimeOnly).
     * @param index token index (must be valid)
     * @return converted value
     */
    [[nodiscard]] constexpr TimestampResult timeOnlyAt(const int16_t index) const
    {
        const auto& field = m_fields[index];
        const auto ms = utils::timeOnlyToMillis(m_data.data() + field.m_position, field.m_length);
        if (ms < 0)
        {
            return unexpected{Result::InvalidLength};
        }
        return std::chrono::milliseconds{ms};
    }

    /**
     * Converts the token at a pre-found index to milliseconds since epoch (UTCDateOnly).
     * @param index token index (must be valid)
     * @return converted value
     */
    [[nodiscard]] constexpr TimestampResult dateOnlyAt(const int16_t index) const
    {
        const auto& field = m_fields[index];
        const auto ms = utils::dateOnlyToEpochUTC(m_data.data() + field.m_position, field.m_length);
        if (ms < 0)
        {
            return unexpected{Result::InvalidLength};
        }
        return std::chrono::milliseconds{ms};
    }

    /**
     * Converts the token at a pre-found index to an enum value.
     * @tparam Enum enum wrapper type
     * @param index token index (must be valid)
     * @return converted enum value
     */
    template <typename Enum>
    [[nodiscard]] constexpr expected<Enum, Result> enumAt(const int16_t index) const
    {
        const auto& field = m_fields[index];
        const auto code = std::string_view{reinterpret_cast<const char*>(m_data.data() + field.m_position), field.m_length};
        const auto value = utils::find<Enum>(code);
        if (value == Enum::Null)
        {
            return unexpected{Result::InvalidValue};
        }
        return value;
    }

    /**
     * Looks up Tag and returns its value as a string view into the message
     * buffer.
     * @tparam Tag tag number to read
     * @tparam Required whether a missing field is an error
     * @tparam Parent context the tag is being looked up in
     * @param depth for ParentType::Group, the nesting depth of the group whose
     *        current entry to read; -1 reads the innermost active scope
     * @return field value, or Result::RequiredFieldMissing/Success if absent
     */
    template <int32_t Tag, bool Required, RecordType Parent>
    [[nodiscard]] constexpr StringResult getString(const int32_t depth = -1) const
    {
        const auto index = findIndex<Tag, Parent>(depth);
        if (index >= 0)
        {
            const auto& field = m_fields[index];
            if constexpr (Required)
            {
                if (field.m_length == 0)
                {
                    return unexpected{Result::InvalidLength};
                }
            }
            return std::string_view{reinterpret_cast<const char*>(m_data.data() + field.m_position), field.m_length};
        }
        return unexpected{Required ? Result::RequiredFieldMissing : Result::Success};
    }

    /**
     * Looks up Tag and parses its value as an unsigned 32-bit integer.
     * @tparam Tag tag number to read
     * @tparam Required whether a missing field is an error
     * @tparam Parent context the tag is being looked up in
     * @param depth for ParentType::Group, the nesting depth of the group whose
     *        current entry to read; -1 reads the innermost active scope
     * @return field value, or Result::RequiredFieldMissing/Success if absent
     */
    template <int32_t Tag, bool Required, RecordType Parent>
    [[nodiscard]] Uint32Result getUint32(const int32_t depth = -1) const
    {
        const auto index = findIndex<Tag, Parent>(depth);
        if (index >= 0)
        {
            return convertToUint32(&m_fields[index]);
        }
        return unexpected{Required ? Result::RequiredFieldMissing : Result::Success};
    }

    /**
     * Looks up Tag and parses its value, with an optional leading '-', as a
     * signed 32-bit integer.
     * @tparam Tag tag number to read
     * @tparam Required whether a missing field is an error
     * @tparam Parent context the tag is being looked up in
     * @param depth for ParentType::Group, the nesting depth of the group whose
     *        current entry to read; -1 reads the innermost active scope
     * @return field value, or Result::RequiredFieldMissing/Success if absent
     */
    template <int32_t Tag, bool Required, RecordType Parent>
    [[nodiscard]] Int32Result getInt32(const int32_t depth = -1) const
    {
        const auto index = findIndex<Tag, Parent>(depth);
        if (index >= 0)
        {
            return convertToInt32(&m_fields[index]);
        }
        return unexpected{Required ? Result::RequiredFieldMissing : Result::Success};
    }

    /**
     * Looks up Tag and parses its value, with an optional leading '-' and an
     * optional decimal point, as a FixedDecimal.
     * @tparam Tag tag number to read
     * @tparam Required whether a missing field is an error
     * @tparam Parent context the tag is being looked up in
     * @param depth for ParentType::Group, the nesting depth of the group whose
     *        current entry to read; -1 reads the innermost active scope
     * @return field value, or Result::RequiredFieldMissing/Success if absent
     */
    template <int32_t Tag, bool Required, RecordType Parent>
    [[nodiscard]] FixedDecimalResult getFixedDecimal(const int32_t depth = -1) const
    {
        const auto index = findIndex<Tag, Parent>(depth);
        if (index >= 0)
        {
            return convertToFixedDecimal(&m_fields[index]);
        }
        return unexpected{Required ? Result::RequiredFieldMissing : Result::Success};
    }

    /**
     * Looks up Tag and parses its value as a FIX UTCTimestamp, returned as
     * milliseconds since the Unix epoch.
     * @tparam Tag tag number to read
     * @tparam Required whether a missing field is an error
     * @tparam Parent context the tag is being looked up in
     * @param depth for ParentType::Group, the nesting depth of the group whose
     *        current entry to read; -1 reads the innermost active scope
     * @return field value, or Result::RequiredFieldMissing/Success if absent
     */
    template <uint32_t Tag, bool Required, RecordType Parent>
    [[nodiscard]] constexpr TimestampResult getTimestamp(const int32_t depth = -1) const
    {
        const auto index = findIndex<Tag, Parent>(depth);
        if (index >= 0)
        {
            const auto& field = m_fields[index];
            const auto ms = cachedTimestamp(m_data.data() + field.m_position, field.m_length);
            if (ms < 0)
            {
                return unexpected{Result::InvalidLength};
            }
            return std::chrono::milliseconds{ms};
        }
        return unexpected{Required ? Result::RequiredFieldMissing : Result::Success};
    }

    /**
     * Looks up Tag and parses its value as a FIX UTCTimeOnly, returned as
     * milliseconds since midnight.
     * @tparam Tag tag number to read
     * @tparam Required whether a missing field is an error
     * @tparam Parent context the tag is being looked up in
     * @param depth for ParentType::Group, the nesting depth of the group whose
     *        current entry to read; -1 reads the innermost active scope
     * @return field value, or Result::RequiredFieldMissing/Success if absent
     */
    template <uint32_t Tag, bool Required, RecordType Parent>
    [[nodiscard]] constexpr TimestampResult getUTCTimeOnly(const int32_t depth = -1) const
    {
        const auto index = findIndex<Tag, Parent>(depth);
        if (index >= 0)
        {
            const auto& field = m_fields[index];
            const auto ms = utils::timeOnlyToMillis(m_data.data() + field.m_position, field.m_length);
            if (ms < 0)
            {
                return unexpected{Result::InvalidLength};
            }
            return std::chrono::milliseconds{ms};
        }
        return unexpected{Required ? Result::RequiredFieldMissing : Result::Success};
    }

    /**
     * Looks up Tag and parses its value as a FIX UTCDateOnly, returned as
     * milliseconds since the Unix epoch at midnight UTC.
     * @tparam Tag tag number to read
     * @tparam Required whether a missing field is an error
     * @tparam Parent context the tag is being looked up in
     * @param depth for ParentType::Group, the nesting depth of the group whose
     *        current entry to read; -1 reads the innermost active scope
     * @return field value, or Result::RequiredFieldMissing/Success if absent
     */
    template <uint32_t Tag, bool Required, RecordType Parent>
    [[nodiscard]] constexpr TimestampResult getUTCDateOnly(const int32_t depth = -1) const
    {
        const auto index = findIndex<Tag, Parent>(depth);
        if (index >= 0)
        {
            const auto& field = m_fields[index];
            const auto ms = utils::dateOnlyToEpochUTC(m_data.data() + field.m_position, field.m_length);
            if (ms < 0)
            {
                return unexpected{Result::InvalidLength};
            }
            return std::chrono::milliseconds{ms};
        }
        return unexpected{Required ? Result::RequiredFieldMissing : Result::Success};
    }

    /**
     * Looks up Tag and maps its single-character value to an enum type via
     * utils::find.
     * @tparam Tag tag number to read
     * @tparam Required whether a missing field is an error
     * @tparam Enum enum type whose from() helper is used for the mapping
     * @tparam Parent context the tag is being looked up in
     * @param depth for ParentType::Group, the nesting depth of the group whose
     *        current entry to read; -1 reads the innermost active scope
     * @return field value, or Result::RequiredFieldMissing/Success if absent
     */
    template <int32_t Tag, bool Required, typename Enum, RecordType Parent>
    [[nodiscard]] constexpr expected<Enum, Result> getEnum(const int32_t depth = -1) const
    {
        const auto index = findIndex<Tag, Parent>(depth);
        if (index >= 0)
        {
            const auto& field = m_fields[index];
            const auto code = std::string_view{reinterpret_cast<const char*>(m_data.data() + field.m_position), field.m_length};
            const auto value = utils::find<Enum>(code);
            if (value == Enum::Null)
            {
                return unexpected{Result::InvalidValue};
            }
            return value;
        }
        return unexpected{Required ? Result::RequiredFieldMissing : Result::Success};
    }

private:
    /**
     * Parses a UTCTimestamp to milliseconds since the epoch, memoizing the
     * expensive YYYYMMDD->days conversion. Successive timestamps that share a
     * date (e.g. SendingTime and TransactTime, or every message in a day's
     * feed) reuse the cached day count and skip the calendar arithmetic. The
     * cache is keyed on the exact 8 date bytes, so distinct dates never
     * collide, and only validated dates are cached. Persists across wrap() to
     * exploit cross-message date locality.
     * @param data UTCTimestamp bytes
     * @param length 17 or 21
     * @return milliseconds since the epoch, or -1 on bad length/value
     */
    [[nodiscard]] int64_t cachedTimestamp(const uint8_t* data, const uint32_t length) const
    {
        if (length < utils::UTCTimestampShortLength)
        {
            return -1;
        }
        uint64_t word;
        std::memcpy(&word, data, sizeof(word));
        int64_t days;
        if (word == m_dateWord)
        {
            days = m_dateDays;
        }
        else
        {
            days = utils::dateToEpochDays(data);
            if (days < 0)
            {
                return -1;
            }
            m_dateWord = word;
            m_dateDays = days;
        }
        return utils::timestampMillisFromDays(data, length, days);
    }

    Buffer m_data{};
    FieldSpan m_fields{};
    TagSpan m_tags{};
    int32_t m_size{};

    std::array<Scope, MaxGroupDepth> m_scopes{};
    int32_t m_scopeDepth{};

    // Memoized date->days for cachedTimestamp(). m_dateWord holds the last 8
    // date bytes seen; the sentinel never matches 8 ASCII digits.
    mutable uint64_t m_dateWord{~0ull};
    mutable int64_t m_dateDays{0};
};

}

#endif //SIMD_FIX_FIELD_DECODER_HPP

