//
// Created by Fredrik Dahlberg on 2026-06-11.
//

#ifndef SIMD_FIX_FIELD_ENCODER_HPP
#define SIMD_FIX_FIELD_ENCODER_HPP

#include <array>
#include <cassert>
#include <cstddef>
#include <limits>
#include <span>
#include <string_view>

#include "org/limitless/simdfix/Types.hpp"
#include "org/limitless/simdfix/utils/Conversions.hpp"

namespace org::limitless::simdfix::encoder { class DataEncoder; }

namespace org::limitless::simdfix::detail::encoder {

// Encodes individual FIX fields ("TAG=VALUE" followed by SOH) into a buffer.
// The lowest-level building block in the encoder stack; MessageEncoder and
// GroupEncoder both hold a reference to one and delegate field encoding to it.
class FieldEncoder
{
    friend class org::limitless::simdfix::encoder::DataEncoder;

    std::span<uint8_t> m_data{};
    uint32_t m_offset{};
    uint32_t m_encodedLength{};
    // Sentinel that aliases no real day window, so the first writeTimestamp()
    // always recomputes the date prefix — including for epoch 0 (a window of
    // [-1, MillisPerDay) would have swallowed the whole first day uninitialized).
    int64_t m_cachedDayStartMillis{std::numeric_limits<int64_t>::min()};
    std::array<uint8_t, 9> m_datePrefix{};

    /**
     * Starts a field: writes "TAG=" after what is encoded so far, leaving
     * encodedLength() as it is until end(). Between the two, the position is kept
     * in a register: a store to the buffer may alias this object, so updating
     * m_encodedLength for each part of a field makes the next part wait for it.
     * @tparam Tag tag number to write
     * @return the offset in the buffer at which the value starts
     */
    template <FixedString Tag>
    [[nodiscard]] uint32_t begin()
    {
        constexpr auto TagPrefix = []
        {
            constexpr auto N = sizeof(Tag) - 1;
            std::array<char, N + 1> buffer{};
            for (std::size_t i = 0; i < N; ++i)
            {
                buffer[i] = Tag.Value[i];
            }
            buffer[N] = '=';
            return buffer;
        }();
        const uint32_t position = m_offset + m_encodedLength;
        std::memcpy(m_data.data() + position, TagPrefix.data(), TagPrefix.size());
        return position + static_cast<uint32_t>(TagPrefix.size());
    }

    /**
     * Ends a field with SOH and adds it to encodedLength().
     * @param position the offset just past the value
     */
    void end(const uint32_t position)
    {
        m_data[position] = FieldEnd;
        m_encodedLength = position + 1 - m_offset;
    }

    /**
     * Writes "TAG=" for the given tag, leaving the value to be appended by the caller.
     * @tparam Tag tag number to write
     */
    template <FixedString Tag>
    void encode()
    {
        m_encodedLength = begin<Tag>() - m_offset;
    }

    /**
     * Writes a FIX UTCTimestamp ("YYYYMMDD-HH:MM:SS.sss", 21 bytes). The "YYYYMMDD-" prefix
     * is cached and only recomputed when millis falls outside the cached day.
     * @param millis milliseconds since the Unix epoch
     * @param dst destination, must have 21 writable bytes
     */
    void writeTimestamp(const int64_t millis, uint8_t* dst)
    {
        if (millis < m_cachedDayStartMillis || millis >= m_cachedDayStartMillis + utils::MillisPerDay)
        {
            const auto days = millis / utils::MillisPerDay;
            m_cachedDayStartMillis = days * utils::MillisPerDay;
            utils::writeDatePrefix(days, m_datePrefix.data());
        }
        const auto millisOfDay = static_cast<uint32_t>(millis - m_cachedDayStartMillis);
        std::memcpy(dst, m_datePrefix.data(), sizeof(m_datePrefix));
        utils::writeTimeOfDay(millisOfDay, dst + sizeof(m_datePrefix));
    }

public:
    FieldEncoder() = default;

    /**
     * Rebinds the encoder to a destination buffer, resetting encodedLength() to 0.
     * @param data destination buffer
     * @param offset byte offset within data at which encoding begins
     */
    void wrap(const std::span<uint8_t> data, const uint32_t offset)
    {
        m_data = data;
        m_offset = offset;
        m_encodedLength = 0;
    }

    /**
     * @return the number of bytes written since the last wrap()
     */
    [[nodiscard]] uint32_t encodedLength() const
    {
        return m_encodedLength;
    }

    /**
     * Writes raw bytes followed by SOH. Used by DataEncoder after writing
     * the tag prefix via encode<Tag>().
     * @param data raw bytes to write
     */
    void writeRaw(const std::span<const uint8_t> data)
    {
        std::memcpy(m_data.data() + m_offset + m_encodedLength, data.data(), data.size());
        m_encodedLength += data.size();
        m_data[m_offset + m_encodedLength] = FieldEnd;
        ++m_encodedLength;
    }

    /**
     * Writes "TAG=VALUE" followed by SOH, e.g. for a repeating group's counter field.
     * @param tag tag number to write
     * @param value value to write
     */
    void encodeField(const uint32_t tag, const uint32_t value)
    {
        uint32_t position = m_offset + m_encodedLength;
        position += utils::uint32ToAscii(tag, m_data, position);
        m_data[position++] = '=';
        position += utils::uint32ToAscii(value, m_data, position);
        end(position);
    }

    /**
     * Writes "TAG=VALUE" followed by SOH for 32-bit (or smaller) signed/unsigned integers.
     * @tparam Tag tag number to write
     * @tparam ValueType integer type of value
     * @param value value to write
     */
    template <FixedString Tag, typename ValueType>
        requires EncodableInteger<ValueType>
    void encode(const ValueType value)
    {
        auto position = begin<Tag>();
        if constexpr (std::is_signed_v<ValueType>)
        {
            position += utils::int32ToAscii(value, m_data, position);
        }
        else
        {
            position += utils::uint32ToAscii(value, m_data, position);
        }
        end(position);
    }

    /**
     * Writes "TAG=VALUE" followed by SOH for 64-bit signed/unsigned integers.
     * @tparam Tag tag number to write
     * @tparam ValueType integer type of value
     * @param value value to write
     */
    template <FixedString Tag, typename ValueType>
        requires EncodableLongInteger<ValueType>
    void encode(const ValueType value)
    {
        auto position = begin<Tag>();
        if constexpr (std::is_signed_v<ValueType>)
        {
            position += utils::int64ToAscii(value, m_data, position);
        }
        else
        {
            position += utils::uint64ToAscii(value, m_data, position);
        }
        end(position);
    }

    /**
     * Writes "TAG=VALUE" followed by SOH, where VALUE is the decimal ASCII
     * representation of a FixedDecimal (see utils::fixedDecimalToAscii).
     * @tparam Tag tag number to write
     * @param value value to write
     */
    template <FixedString Tag>
    void encode(const utils::FixedDecimal value)
    {
        auto position = begin<Tag>();
        position += utils::fixedDecimalToAscii(value.mantissa(), -8, m_data, position);
        end(position);
    }

    /**
     * Writes "TAG=VALUE" followed by SOH, where VALUE is a FIX UTCTimestamp
     * derived from the given duration (see writeTimestamp()).
     * @tparam Tag tag number to write
     * @tparam DurationType std::chrono::duration type of duration
     * @param duration time since the Unix epoch
     */
    template <FixedString Tag, typename DurationType>
        requires EncodableDuration<DurationType>
    void encode(const DurationType duration)
    {
        auto position = begin<Tag>();
        const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(duration).count();
        writeTimestamp(millis, m_data.data() + position);
        position += utils::UTCTimestampLength;
        end(position);
    }

    /**
     * Writes "TAG=VALUE" followed by SOH, where VALUE is a FIX UTCTimeOnly
     * ("HH:MM:SS.sss").
     * @tparam Tag tag number to write
     * @param duration time since midnight
     */
    template <FixedString Tag>
    void encodeUTCTimeOnly(const std::chrono::milliseconds duration)
    {
        auto position = begin<Tag>();
        utils::writeTimeOfDay(static_cast<uint32_t>(duration.count()), m_data.data() + position);
        position += utils::UTCTimeOnlyLength;
        end(position);
    }

    /**
     * Writes "TAG=VALUE" followed by SOH, where VALUE is a FIX UTCDateOnly
     * ("YYYYMMDD").
     * @tparam Tag tag number to write
     * @param duration time since the Unix epoch
     */
    template <FixedString Tag>
    void encodeUTCDateOnly(const std::chrono::milliseconds duration)
    {
        auto position = begin<Tag>();
        utils::writeDateOnly(duration.count() / utils::MillisPerDay, m_data.data() + position);
        position += utils::UTCDateOnlyLength;
        end(position);
    }

    /**
     * Writes "TAG=VALUE" followed by SOH, where VALUE is the FIX string code
     * for the given enum value, obtained from the enum's code() helper. Null
     * values are skipped for optional fields; required fields assert non-null.
     * @tparam Tag tag number to write
     * @tparam Required whether a null value is a programming error
     * @tparam WrapperType scoped enum type whose code() helper is used for the mapping
     * @param value enum value to write
     */
    template <FixedString Tag, bool Required, typename WrapperType>
        requires EncodableEnumWrapper<WrapperType>
    void encode(const WrapperType value)
    {
        if (value == WrapperType::Null)
        {
            if constexpr (Required)
            {
                assert(false && "Required enum field has null value");
            }
            return;
        }
        encode<Tag, std::string_view>(code(value));
    }

    /**
     * Writes "TAG=VALUE" followed by SOH for string-valued fields.
     * @tparam Tag tag number to write
     * @tparam ValueType unused; present for symmetry with the other encode() overloads
     * @param value value to write
     */
    template <FixedString Tag, typename ValueType>
    void encode(const std::string_view value)
    {
        auto position = begin<Tag>();
        const auto size = value.size();
        if (size == 1)
        {   // most enum codes; spares the call that a copy of unknown length takes
            m_data[position] = static_cast<uint8_t>(value.front());
        }
        else
        {
            std::memcpy(m_data.data() + position, value.data(), size);
        }
        position += static_cast<uint32_t>(size);
        end(position);
    }

    /**
     * Writes "TAG=VALUE" followed by SOH for a nullable 32-bit integer.
     * Skips encoding entirely when the value is null.
     * @tparam Tag tag number to write
     * @tparam NullableType nullable integer type
     * @param value nullable value to write
     */
    template <FixedString Tag, typename NullableType>
        requires EncodableOptionalInteger<NullableType>
    void encode(const NullableType& value)
    {
        if (value.hasValue())
        {
            encode<Tag>(value.value());
        }
    }

    /**
     * Writes "TAG=VALUE" followed by SOH for a nullable 64-bit integer.
     * Skips encoding entirely when the value is null.
     * @tparam Tag tag number to write
     * @tparam NullableType nullable long integer type
     * @param value nullable value to write
     */
    template <FixedString Tag, typename NullableType>
        requires EncodableOptionalLongInteger<NullableType>
    void encode(const NullableType& value)
    {
        if (value.hasValue())
        {
            encode<Tag>(value.value());
        }
    }

    /**
     * Writes "TAG=VALUE" followed by SOH for a nullable string.
     * Skips encoding entirely when the value is null.
     * @tparam Tag tag number to write
     * @tparam NullableType nullable string type
     * @param value nullable value to write
     */
    template <FixedString Tag, typename NullableType>
        requires EncodableOptionalString<NullableType>
    void encode(const NullableType& value)
    {
        if (value.hasValue())
        {
            encode<Tag, std::string_view>(value.value());
        }
    }

    /**
     * Writes "TAG=VALUE" followed by SOH for a nullable FixedDecimal.
     * Skips encoding entirely when the value is null.
     * @tparam Tag tag number to write
     * @tparam NullableType nullable FixedDecimal type
     * @param value nullable value to write
     */
    template <FixedString Tag, typename NullableType>
        requires EncodableOptionalFixedDecimal<NullableType>
    void encode(const NullableType& value)
    {
        if (value.hasValue())
        {
            encode<Tag>(value.value());
        }
    }

    template <FixedString Tag, FixedString Value>
    static uint32_t encode(const uint32_t offset, std::span<uint8_t> buffer)
    {
        return encode<char>(std::span(Tag), std::span(Value), offset, buffer);
    }

    static uint32_t encode(const std::string& tag, const std::string& value,
                           const uint32_t offset, std::span<uint8_t> buffer)
    {
        std::memcpy(buffer.data() + offset, tag.data(), tag.size());
        uint32_t encodedLength = tag.size();
        buffer[offset + encodedLength] = '=';
        ++encodedLength;
        std::memcpy(buffer.data() + offset + encodedLength, value.data(), value.size());
        encodedLength += value.size();
        buffer[offset + encodedLength] = FieldEnd;
        ++encodedLength;
        return encodedLength;
    }

};

}

#endif //SIMD_FIX_FIELD_ENCODER_HPP
