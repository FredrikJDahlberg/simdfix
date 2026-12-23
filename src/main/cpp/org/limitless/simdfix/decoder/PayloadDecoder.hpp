//
// Created by Fredrik Dahlberg on 2026-04-11.
//

#ifndef SIMD_FIX_PAYLOAD_DECODER_HPP
#define SIMD_FIX_PAYLOAD_DECODER_HPP

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <limits>
#include <span>
#include <type_traits>

#include "org/limitless/simdfix/Types.hpp"
#include "org/limitless/simdfix/decoder/PayloadHandler.hpp"
#include "org/limitless/simdfix/detail/Tokens.hpp"
#include "org/limitless/simdfix/detail/simd/Uint8x16.hpp"
#include "org/limitless/simdfix/utils/Conversions.hpp"

namespace org::limitless::simdfix::decoder {

using namespace org::limitless::simdfix::detail;
using namespace org::limitless::simdfix::detail::simd;

struct NoDataFields
{
    static constexpr int32_t dataTag(const uint16_t)
    {
        return -1;
    }
};

/**
 * SIMD tokenizer for raw FIX message bytes. Scans the buffer 64 bytes at a
 * time for field ends (SOH) and reads the tag that follows each one, filling a
 * fixed-size Field[] array (position + tag + length, no copies) and a
 * parallel tag array. Also validates BeginString, BodyLength, and the
 * trailing CheckSum. Only digits between a SOH and a '=' are a tag, so a value
 * may hold '='. Define SIMDFIX_TRACE to print every parsed block and token to
 * stdout.
 *
 * Each generated spec provides a PayloadDecoder<Protocol> alias that fills in
 * MaxFields and DataFields from its config.
 *
 * @tparam Protocol FIX protocol version enumerator of a generated spec (e.g.
 *         Protocol::FIXT_1_1); its wire code, found by code(Protocol) through
 *         argument-dependent lookup, is the BeginString validated on parse()
 * @tparam MaxFields capacity of the token array, i.e. the most fields one message may have
 * @tparam DataFields compile-time schema providing dataTag(uint16_t) for
 *         binary-safe data field skipping; NoDataFields disables the skip
 */
template <auto Protocol, std::size_t MaxFields, typename DataFields = NoDataFields>
    requires std::is_enum_v<decltype(Protocol)>
class BasicPayloadDecoder
{
    static constexpr size_t MaxSize = MaxFields;

    static constexpr uint32_t RequiredFieldCount = 7;
    static constexpr uint32_t MessageFragmentLimit = 32;
    static constexpr uint32_t MaxTagDigits = 5;
    static constexpr uint32_t BlockSize = 64; // bytes scanned at a time, one bit each in a uint64_t
    static constexpr uint32_t CheckSumTrailerLength = 7; // "10=nnn" SOH
    // Token positions are 16-bit, so no byte beyond this can be part of a message.
    static constexpr size_t MaxLength = std::numeric_limits<uint16_t>::max();
    static_assert(MaxFields >= RequiredFieldCount, "MaxFields cannot hold the required fields");

    static constexpr std::string_view ProtocolCode = code(Protocol);
    static constexpr uint32_t ProtocolLength = static_cast<uint32_t>(ProtocolCode.size());
    static constexpr auto ProtocolPrefix = []
    {
        std::array<uint8_t, ProtocolLength + 3> result{};
        result[0] = '8';
        result[1] = '=';
        for (std::size_t i = 0; i < ProtocolLength; ++i)
        {
            result[i + 2] = static_cast<uint8_t>(ProtocolCode[i]);
        }
        result[ProtocolLength + 2] = FieldEnd;
        return result;
    }();

    static inline const Uint8x16 FieldEndsBlock{FieldEnd};

    std::array<Field, MaxSize> m_fields{};
    std::array<uint16_t, MaxSize> m_tags{};

    size_t m_count{};

public:
    using position_t = uint32_t;
    using length_t = uint16_t;
    using value_t = uint16_t;
    using data_t = uint8_t;

    BasicPayloadDecoder() = default;
    ~BasicPayloadDecoder() = default;

    BasicPayloadDecoder(const BasicPayloadDecoder&) = delete;
    BasicPayloadDecoder& operator=(const BasicPayloadDecoder&) = delete;
    BasicPayloadDecoder(BasicPayloadDecoder&&) = delete;
    BasicPayloadDecoder& operator=(BasicPayloadDecoder&&) = delete;

    /**
     * Used for testing.
     * @return the tokens produced by the most recent parse() call
     */
    [[nodiscard]] std::span<Field> fields() noexcept
    {
        return { m_fields.data(), m_count };
    }

    /**
     * Tokenizes buffer and, on success, hands the whole TokenizedMessage to
     * handler. The handler recovers the MsgType with message.messageId() and
     * dispatches accordingly.
     * @param buffer raw FIX message bytes
     * @param handler receives the tokenized message via handle(); see
     *        PayloadHandler
     * @return Result::Success and handler's status, or the tokenizer's
     *         failure status if parsing failed
     */
    template <PayloadHandler Handler>
    ParseResult parse(const Buffer buffer, Handler& handler)
    {
        auto result = parse(buffer);
        if (result.m_status != Result::Success)
        {
            return { result.m_processed, result.m_status };
        }

        const TokenizedMessage message{buffer, {m_fields.data(), m_count}, {m_tags.data(), m_count},
            static_cast<int32_t>(m_count)};
        result.m_status = handler.handle(message);
        return result;
    }

    /**
     * Tokenizes buffer into m_fields/m_tags: validates BeginString, locates
     * every field up to the CheckSum, and validates BodyLength and CheckSum.
     * @param buffer raw FIX message bytes; may hold more than one message, of
     *        which the first is parsed
     * @return Result::Success with the number of bytes processed, or a
     *         failure status (e.g. Result::MessageFragment if buffer ends
     *         mid-message, Result::TooManyFields if the message has more than
     *         MaxFields fields)
     */
    ParseResult parse(const Buffer buffer)
    {
        m_count = 0;
        if (buffer.size() < MessageFragmentLimit)
        {
            return { 0, Result::MessageFragment };
        }
        if (std::memcmp(buffer.data(), ProtocolPrefix.data(), ProtocolPrefix.size()) != 0)
        {   // a corrupt stream should be closed
            return { 0, Result::InvalidBeginString };
        }

        m_fields[BeginStringPosition] = { 2, 8, ProtocolLength };
        m_tags[BeginStringPosition] = 8;
        // Read by position below even if the message ends before them.
        m_fields[BodyLengthPosition] = {};
        m_fields[MessageTypePosition] = {};

        const auto* data = buffer.data();
        const auto length = static_cast<position_t>(std::min(buffer.size(), MaxLength));
        const auto scanned = tokenize(data, length);
        trace(data, length);
        const auto result = scanned == Scan::Complete ? checkMessage(data) :
            ParseResult{ 0, scanned == Scan::Overflow ? Result::TooManyFields : incompleteStatus(data, length) };
        if (result.m_status != Result::Success)
        {
            m_fields[m_count - 1].m_tag = 0;
        }
        return result;
    }

private:

    enum class Scan
    {
        Complete,   // the CheckSum field was reached, and is whole
        Incomplete, // the buffer ended first, or a data field's length is wrong
        Overflow    // more than MaxFields fields
    };

    /**
     * Finds the SOH bytes in the block at offset. The last block of the buffer
     * is read as its last BlockSize bytes, or from a copy if the buffer is
     * shorter than a block, so nothing beyond the buffer is touched.
     * @param data raw message bytes
     * @param length number of bytes at data
     * @param offset start of the block, less than length
     * @return bit i set where the byte at offset + i is a SOH
     */
    [[nodiscard]] static uint64_t fieldEndFlags(const data_t* data, const position_t length, const position_t offset)
    {
        if (offset + BlockSize <= length) [[likely]]
        {
            return equalBits64(data + offset, FieldEndsBlock);
        }
        if (length >= BlockSize) [[likely]]
        {
            return equalBits64(data + length - BlockSize, FieldEndsBlock) >> (offset + BlockSize - length);
        }
        data_t padded[BlockSize]{};
        std::memcpy(padded, data, length);
        return equalBits64(padded, FieldEndsBlock);
    }

    /**
     * Reads the tag starting at position: 1 to MaxTagDigits digits followed by '='.
     * @param data raw message bytes
     * @param length number of bytes at data
     * @param position first byte after a SOH
     * @param digits set to the number of digits read
     * @return the tag, 0 if its number does not fit a tag, or -1 if there is no tag here
     */
    [[nodiscard]] static int32_t tagAt(const data_t* data, const position_t length, const position_t position,
                                       uint32_t& digits)
    {
        uint64_t word = 0;
        if (position + sizeof(word) <= length) [[likely]]
        {
            std::memcpy(&word, data + position, sizeof(word));
        }
        else
        {
            for (position_t i = position; i < length; ++i)
            {
                word |= static_cast<uint64_t>(data[i]) << (8 * (i - position));
            }
        }
        digits = static_cast<uint32_t>(std::countr_zero(utils::findByte(TagEnd, word))) >> 3;
        if (digits == 0 || digits > MaxTagDigits) [[unlikely]]
        {
            return -1;
        }
        // The digits' values in the high bytes, zeros below: as if zero-padded to 8 digits.
        uint64_t number = (word - utils::AsciiZeros) << (8 * (sizeof(word) - digits));
        if ((((number + 0x7676767676767676ULL) | number) & 0x8080808080808080ULL) != 0) [[unlikely]]
        {
            return -1; // a byte that is not 0-9
        }
        number = number * 10 + (number >> 8);
        number = ((number & utils::SwarMask) * utils::SwarFactor1 +
                  (number >> 16 & utils::SwarMask) * utils::SwarFactor2) >> 32;
        return number <= std::numeric_limits<uint16_t>::max() ? static_cast<int32_t>(number) : 0;
    }

    /**
     * Locates the message's fields. Each SOH followed by a tag ends one field
     * and starts the next; a SOH followed by anything else is left in the
     * value. The payload of a data field is skipped by its length field, so it
     * may hold any bytes.
     * @param data raw message bytes, starting with ProtocolPrefix
     * @param length number of bytes at data
     * @return whether the CheckSum field was reached
     */
    [[nodiscard]] Scan tokenize(const data_t* data, const position_t length)
    {
        size_t count = 1;
        auto result = Scan::Incomplete;
        position_t offset = 0;
        uint64_t flags = 0;
        const auto seek = [&](const position_t position)
        {
            offset = position / BlockSize * BlockSize;
            flags = fieldEndFlags(data, length, offset) & (~0ULL << (position - offset));
        };
        seek(ProtocolLength + 2);
        while (true)
        {
            if (flags == 0)
            {
                offset += BlockSize;
                if (offset >= length)
                {
                    break;
                }
                flags = fieldEndFlags(data, length, offset);
                continue;
            }
            const position_t fieldEnd = offset + static_cast<position_t>(std::countr_zero(flags));
            flags &= flags - 1;

            uint32_t digits;
            const auto tag = tagAt(data, length, fieldEnd + 1, digits);
            if (tag < 0) [[unlikely]]
            {
                continue;
            }
            const position_t position = fieldEnd + digits + 2;
            if (tag == CheckSumTag && position + CheckSumValueLength + 1 > length) [[unlikely]]
            {
                break;
            }
            if (count == MaxSize) [[unlikely]]
            {
                result = Scan::Overflow;
                break;
            }
            auto& previous = m_fields[count - 1];
            previous.m_length = static_cast<uint16_t>(fieldEnd - previous.m_position);
            m_fields[count] = { static_cast<uint16_t>(position), static_cast<uint16_t>(tag), 0 };
            m_tags[count] = static_cast<uint16_t>(tag);
            ++count;
            if (tag == CheckSumTag)
            {
                result = Scan::Complete;
                break;
            }
            if (DataFields::dataTag(previous.m_tag) == tag) [[unlikely]]
            {
                const uint64_t payload = utils::asciiToUint64(data + previous.m_position, previous.m_length, false);
                if (payload >= length - position || data[position + payload] != FieldEnd)
                {
                    break;
                }
                seek(position + static_cast<position_t>(payload));
            }
        }
        m_count = count;
        auto& last = m_fields[count - 1];
        last.m_length = static_cast<uint16_t>(result == Scan::Complete ? CheckSumValueLength : length - last.m_position);
        return result;
    }

    /**
     * Tells a message that is still arriving from one that is broken.
     * @param data raw message bytes
     * @param length number of bytes at data
     * @return Result::MessageFragment unless all the bytes BodyLength calls for
     *         are here, in which case the CheckSum field is not where it should be
     */
    [[nodiscard]] Result incompleteStatus(const data_t* data, const position_t length) const
    {
        const auto& body = m_fields[BodyLengthPosition];
        const uint64_t bodyLength = utils::asciiToUint64(data + body.m_position, body.m_length, false);
        const uint64_t messageStart = body.m_position + body.m_length + 1U;
        if (m_count <= MessageTypePosition || bodyLength > length ||
            messageStart + bodyLength + CheckSumTrailerLength > length)
        {
            return Result::MessageFragment;
        }
        return Result::InvalidCheckSumTag;
    }

    /**
     * Validates BodyLength against the actual message size, checks for the
     * minimum required field count and the MsgType tag, and verifies the
     * CheckSum. Called once the CheckSum field has been found.
     * @param data raw message bytes
     * @return Result::Success or the first validation failure, with the number
     *         of bytes in the message
     */
    [[nodiscard]] ParseResult checkMessage(const data_t* data) const
    {
        const position_t checkSumPosition = m_fields[m_count - 1].m_position;
        const position_t processed = checkSumPosition + CheckSumValueLength + 1;
        const auto& body = m_fields[BodyLengthPosition];
        if (body.m_tag != BodyLengthTag)
        {
            return { processed, Result::InvalidBodyLengthTag };
        }
        // The CheckSum's SOH "10=" precedes its value: 3 bytes that BodyLength does not count.
        const uint64_t byteCount = checkSumPosition - 3 - (body.m_position + body.m_length + 1U);
        if (m_count == BodyLengthPosition + 1 ||
            byteCount != utils::asciiToUint64(data + body.m_position, body.m_length, false))
        {
            return { processed, Result::InvalidBodyLength };
        }
        if (m_fields[MessageTypePosition].m_tag != MessageTypeTag)
        {
            return { processed, Result::InvalidMessageTypeTag };
        }
        if (m_count < RequiredFieldCount)
        {
            return { processed, Result::RequiredFieldMissing };
        }
        return { processed, checkCheckSum(data, checkSumPosition) };
    }

    /**
     * Validates the CheckSum field's format and its value against the sum of
     * all preceding bytes.
     * @param data raw message bytes
     * @param position start of the CheckSum's value; the required fields
     *        before it put it well past the first 16 bytes
     * @return Result::Success, Result::InvalidCheckSumTag if the field is not
     *         SOH "10=nnn" SOH, or Result::InvalidCheckSum if the value does
     *         not match
     */
    [[nodiscard]] static Result checkCheckSum(const data_t* data, const position_t position)
    {
        if (data[position - 4] != FieldEnd || data[position - 3] != '1' || data[position - 2] != '0' ||
            data[position + CheckSumValueLength] != FieldEnd)
        {
            return Result::InvalidCheckSumTag;
        }

        // Selects the last n bytes of a block when loaded from KeepLast + n.
        alignas(16) static constexpr data_t KeepLast[32] = {
            0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
            255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 };
        const position_t end = position - 3;
        ChecksumAccumulator sum;
        Uint8x16 block;
        position_t offset = 0;
        for (; offset + Uint8x16::Size <= end; offset += Uint8x16::Size)
        {
            block.load(data + offset);
            sum.add(block);
        }
        Uint8x16 keep;
        keep.load(KeepLast + (end - offset));
        block.load(data + end - Uint8x16::Size);
        block &= keep;
        sum.add(block);

        return utils::asciiToUint64(data + position, CheckSumValueLength, false) == (sum.value() & 0xff) ?
            Result::Success : Result::InvalidCheckSum;
    }

    /**
     * Prints the message's blocks and tokens if SIMDFIX_TRACE is defined.
     */
    void trace([[maybe_unused]] const data_t* data, [[maybe_unused]] const position_t length) const
    {
#if defined(SIMDFIX_TRACE)
        for (position_t offset = 0; offset < length; offset += Uint8x16::Size)
        {
            utils::print(std::min(Uint8x16::Size, length - offset), data + offset);
        }
        for (size_t i = 0; i < m_count; ++i)
        {
            std::printf("%3zu tag = %3d, pos = %3d, len = %3d\n", i,
                m_fields[i].m_tag, m_fields[i].m_position, m_fields[i].m_length);
        }
#endif
    }
};

}

#endif //SIMD_FIX_PAYLOAD_DECODER_HPP
