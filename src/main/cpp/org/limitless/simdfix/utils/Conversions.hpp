//
// Created by Fredrik Dahlberg on 2026-04-23.
//

#ifndef SIMD_FIX_CONVERSIONS_HPP
#define SIMD_FIX_CONVERSIONS_HPP

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <chrono>
#include <span>
#include <bit>
#include <algorithm>
#include <array>
#include <utility>

namespace org::limitless::simdfix::utils {

/**
 * Debug helper: prints length bytes from buffer, one per column, with
 * non-printable bytes shown as '?' and SOH (0x01) shown as '|'.
 * @param length number of bytes to print
 * @param buffer bytes to print
 */
inline void print(const uint32_t length, const uint8_t* buffer)
{
    for (uint32_t i = 0; i < length; ++i)
    {
        const auto ch = buffer[i];
        std::printf("%2c ", std::isprint(ch) ? ch : ch == 1 ? '|' : '?');
    }
    std::printf("\n");
}

inline constexpr uint32_t PowersOf10_32[] = {
    1, 10, 100, 1'000, 10'000, 100'000,
    1'000'000, 10'000'000, 100'000'000, 1'000'000'000
};

inline constexpr uint64_t PowersOf10_64[] = {
    1ULL, 10ULL, 100ULL, 1'000ULL, 10'000ULL, 100'000ULL,
    1'000'000ULL, 10'000'000ULL, 100'000'000ULL, 1'000'000'000ULL,
    10'000'000'000ULL, 100'000'000'000ULL, 1'000'000'000'000ULL,
    10'000'000'000'000ULL, 100'000'000'000'000ULL, 1'000'000'000'000'000ULL,
    10'000'000'000'000'000ULL, 100'000'000'000'000'000ULL,
    1'000'000'000'000'000'000ULL, 10'000'000'000'000'000'000ULL
};

/**
 * Multiplies value by 10^power.
 * @param value value to scale
 * @param power power of ten, 0-9; values outside this range return value unchanged
 * @return value * 10^power
 */
[[nodiscard]] constexpr uint32_t scale(const uint32_t value, const uint32_t power)
{
    return power < std::size(PowersOf10_32) ? value * PowersOf10_32[power] : value;
}

/**
 * Multiplies value by 10^power.
 * @param value value to scale
 * @param power power of ten, 0-19; values outside this range return value unchanged
 * @return value * 10^power
 */
[[nodiscard]] constexpr uint64_t scale(const uint64_t value, const uint32_t power)
{
    return power < std::size(PowersOf10_64) ? value * PowersOf10_64[power] : value;
}

inline constexpr int64_t MillisPerDay = 24 * 60 * 60 * 1'000;

inline constexpr uint32_t UTCTimestampShortLength = 17; // "YYYYMMDD-HH:MM:SS"
inline constexpr uint32_t UTCTimestampLength = 21;      // "YYYYMMDD-HH:MM:SS.sss"
inline constexpr uint32_t UTCTimeOnlyShortLength = 8;   // "HH:MM:SS"
inline constexpr uint32_t UTCTimeOnlyLength = 12;       // "HH:MM:SS.sss"
inline constexpr uint32_t UTCDateOnlyLength = 8;        // "YYYYMMDD"

inline constexpr uint64_t SwarMask = 0x000000FF000000FF;
inline constexpr uint64_t SwarFactor1 = 0x000F424000000064; // 100 + (1000000ULL << 32)
inline constexpr uint64_t SwarFactor2 = 0x0000271000000001; // 1 + (10000ULL << 32)

/**
 * Parses up to 8 ASCII digits using SWAR digit parsing and adds the result to
 * value * 10^length.
 * See https://lemire.me/blog/2022/01/21/swar-explained-parsing-eight-digits/
 * @param value accumulator the parsed digits are added to, scaled by 10^length
 * @param digits ASCII digits; must have at least sizeof(uint64_t) readable
 *               bytes, bytes beyond length are shifted out and do not affect
 *               the result
 * @param length number of digits to parse, 0-8
 * @return value * 10^length + the value of the parsed digits
 */
[[nodiscard]] inline uint32_t asciiToUin32(const uint32_t value, const uint8_t* digits, const uint32_t length)
{
    uint64_t number = 0;
    if (length != 0)
    {
        std::memcpy(&number, digits, sizeof(uint64_t));
        number <<= (sizeof(uint64_t) - length) * 8;
    }
    number = number * 10 + (number >> 8); // val = (val * 2561) >> 8;
    number = ((number & SwarMask) * SwarFactor1 + (number >> 16 & SwarMask) * SwarFactor2) >> 32;
    return static_cast<uint32_t>(scale(value, length) + number);
}

inline constexpr uint64_t AsciiZeros = 0x3030303030303030ULL;

/**
 * Parses ASCII digits as an unsigned 64-bit integer, using SWAR digit parsing
 * for the first 8 digits when padded.
 * @tparam CharType 1-byte character type
 * @param digits ASCII digits; if padded, must have at least sizeof(uint64_t)
 *               readable bytes, bytes beyond length are shifted out and do
 *               not affect the result
 * @param length number of digits to parse
 * @param padded true to use the SWAR fast path (digits has at least 8
 *               readable bytes), false to parse digit-by-digit
 * @return parsed value, or 0 if length is 0
 */
template <typename CharType>
[[nodiscard]] uint64_t asciiToUint64(const CharType* digits, const uint32_t length, const bool padded)
{
    static_assert(sizeof(CharType) == 1, "asciiToUint64 only accepts 1-byte data type arrays.");

    if (length == 0)
    {
        return 0;
    }
    uint64_t number = 0;
    if (padded)
    {
        const uint32_t shift = (sizeof(uint64_t) - std::min(length, 8U)) * 8;
        uint64_t raw;
        std::memcpy(&raw, digits, sizeof(raw));
        number = (raw << shift) | (AsciiZeros & ((1ULL << shift) - 1));
        number -= AsciiZeros;
        number = number * 10 + (number >> 8); // val = (val * 2561) >> 8;
        number = ((number & SwarMask) * SwarFactor1 + (number >> 16 & SwarMask) * SwarFactor2) >> 32;
    }
    else
    {
        for (uint32_t i = 0; i < length; ++i)
        {
            number *= 10;
            number += digits[i] - '0';
        }
    }
    return number;
}

/**
 * Parses ASCII digits as an unsigned 64-bit integer and adds the result to
 * value * 10^length.
 * @tparam T 1-byte character type
 * @param value accumulator the parsed digits are added to, scaled by 10^length
 * @param digits ASCII digits; if padded, must have at least sizeof(uint64_t)
 *               readable bytes, bytes beyond length are shifted out and do
 *               not affect the result
 * @param length number of digits to parse
 * @param padded true to use the SWAR fast path (digits has at least 8
 *               readable bytes), false to parse digit-by-digit
 * @return value * 10^length + the value of the parsed digits
 */
template <typename T>
[[nodiscard]] uint64_t asciiToUint64(const uint64_t value, const T* digits, const uint32_t length, const bool padded)
{
    return scale(value, length) + asciiToUint64(digits, length, padded);
}

/**
 * Parses ASCII digits with an optional leading '-' as a signed 32-bit integer.
 * @param digits ASCII digits, optionally preceded by '-'
 * @param length total length, including the leading '-' if present
 * @return parsed value
 */
[[nodiscard]] inline int32_t asciiToInt32(const uint8_t* digits, const uint32_t length)
{
    if (length != 0 && digits[0] == '-')
    {
        const uint64_t magnitude = asciiToUint64(digits + 1, length - 1, false);
        return static_cast<int32_t>(-static_cast<int64_t>(magnitude));
    }
    return static_cast<int32_t>(asciiToUint64(digits, length, false));
}

/**
 * Wraps a string literal as a span of bytes, excluding the terminating
 * null character.
 * @tparam N size of the string literal, including the null terminator
 * @param str string literal to view
 * @return span over the literal's N - 1 characters
 */
template<size_t N>
[[nodiscard]] constexpr auto makeSpan(const char (& str)[N]) noexcept
{
    return std::span<const uint8_t, N - 1>(reinterpret_cast<const uint8_t*>(str), N - 1);
}

/**
 * SWAR search for a byte value within a little-endian-packed uint64_t.
 * @param value byte value to find
 * @param bytes 8 bytes packed into a uint64_t
 * @return for each matching byte, the high bit of that byte's lane is set;
 *         all other bits are 0
 */
[[nodiscard]] inline uint64_t findByte(const uint8_t value, uint64_t bytes)
{
    const uint64_t mask = 0x01010101'01010101ULL * value;
    bytes ^= mask;
    bytes = (bytes - 0x01010101'01010101ULL) & ~bytes & 0x80808080'80808080ULL;
    return bytes;
}

inline constexpr uint32_t MaxUint32Digits = 10;
inline constexpr uint32_t MaxInt32Chars = 11;
inline constexpr uint32_t MaxDecimalChars = 20;

/**
 * SWAR check that all bytes in [data, data+length) are ASCII digits ('0'-'9').
 * @param data pointer to the bytes to check; at least 8 must be readable
 * @param length number of bytes to validate, at least 1
 * @return true if every byte is a digit
 */
[[nodiscard]] inline bool isDigits(const uint8_t* data, uint32_t length)
{
    for (; length > 8; ++data, --length)
    {   // leaves the last 8, which the word below covers
        if (*data < '0' || *data > '9')
        {
            return false;
        }
    }
    uint64_t word = 0;
    std::memcpy(&word, data, sizeof(word));
    const uint64_t biased = word | 0x8080808080808080ULL;
    const uint64_t sub = biased - AsciiZeros;
    const uint64_t below = ~sub & 0x8080808080808080ULL;
    const uint64_t digits = sub & 0x7F7F7F7F7F7F7F7FULL;
    const uint64_t above = (digits + 0x7676767676767676ULL) & 0x8080808080808080ULL;
    const uint64_t mask = length < 8 ? (1ULL << (length * 8)) - 1 : ~0ULL;
    return ((below | above | (word & 0x8080808080808080ULL)) & mask) == 0;
}

/**
 * Checks and parses up to 8 ASCII digits at once. Reads the 8 bytes that end
 * with the last digit, so it never reads past the digits.
 * @param end just past the last digit; the 8 bytes before it must be readable
 * @param length number of digits, 1-8
 * @param value receives the parsed value; unspecified if the result is false
 * @return true if every byte is a digit
 */
[[nodiscard]] inline bool parseDigits(const uint8_t* end, const uint32_t length, uint32_t& value)
{
    uint64_t word;
    std::memcpy(&word, end - sizeof(word), sizeof(word));
    // The bytes before the first digit become zeros.
    word = (word ^ AsciiZeros) & (~0ULL << (8 * (sizeof(word) - length)));
    const uint64_t invalid = ((word + 0x7676767676767676ULL) | word) & 0x8080808080808080ULL;
    word = word * 10 + (word >> 8);
    word = ((word & SwarMask) * SwarFactor1 + (word >> 16 & SwarMask) * SwarFactor2) >> 32;
    value = static_cast<uint32_t>(word);
    return invalid == 0;
}

/**
 * Divides number by a compile-time constant divisor using a multiply-and-shift
 * approximation, avoiding a hardware division instruction.
 * @tparam Divisor compile-time divisor; must be 10, 100, 1'000, or 10'000
 * @param number value to divide
 * @return number / Divisor
 */
template <uint32_t Divisor>
[[nodiscard]] uint32_t fastDivide(const uint32_t number)
{
    static_assert(Divisor == 10 || Divisor == 100 || Divisor == 1'000 || Divisor == 10'000,
                  "unsupported fastDivide compile time divisor");
    if constexpr (Divisor == 10)
    {
        return static_cast<uint32_t>(number * 0xCCCCCCCDULL >> 35);
    }
    else if constexpr (Divisor == 100)
    {
        return static_cast<uint32_t>(number * 0x51EB851FULL >> 37);
    }
    else if constexpr (Divisor == 1000)
    {
        return static_cast<uint32_t>((number * 0x20C49BA6ULL) >> 39);
    }
    else if constexpr (Divisor == 10000)
    {
        return static_cast<uint32_t>(number * 0xD1B71759ULL >> 45);
    }
}

/**
 * Converts a Gregorian calendar date to a day count relative to the Unix
 * epoch (1970-01-01), using Howard Hinnant's days-from-civil algorithm.
 * @param year calendar year, e.g. 2026
 * @param month calendar month, 1-12
 * @param day day of month, 1-31
 * @return days since 1970-01-01 (negative for earlier dates)
 */
[[nodiscard]] inline int64_t daysSince1970(int32_t year, const int32_t month, const int32_t day) noexcept
{
    // Shift the calendar so that March is the first month of the "built-in" year.
    // This trick moves the leap day (Feb 29) to the very end of the calculation loop,
    // making the leap year distribution perfectly linear without if/else blocks.
    year -= (month <= 2) ? 1 : 0;

    const int64_t era = fastDivide<100>(static_cast<uint32_t>(year >= 0 ? year : year - 399)) >> 2;
    const int64_t yoe = static_cast<uint32_t>(year - era * 400);            // Year of era
    const int64_t doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1; // Day of year
    const int64_t doe = yoe * 365 + yoe / 4 - fastDivide<100>(static_cast<uint32_t>(yoe)) + doy;              // Day of era
    return era * 146097 + doe - 719468;
}

/**
 * Parses an 8-digit FIX date ("YYYYMMDD") into days since the Unix epoch. The
 * heavy part of UTCTimestamp/UTCDateOnly parsing; factored out so callers can
 * memoize it across fields that share a date (see FieldDecoder).
 * @param data date bytes; must have at least sizeof(uint64_t) readable bytes
 * @return days since 1970-01-01, or -1 if the month/day are out of range
 */
[[nodiscard]] inline int64_t dateToEpochDays(const uint8_t* data)
{
    const auto date = static_cast<uint32_t>(asciiToUint64(data, 8, true));
    const uint32_t years = fastDivide<10000>(date);
    const uint32_t month = fastDivide<100>(date - 10000 * years);
    const uint32_t day = date - 100 * fastDivide<100>(date);
    if (month < 1 || month > 12 || day < 1 || day > 31)
    {
        return -1;
    }
    return daysSince1970(static_cast<int32_t>(years), static_cast<int32_t>(month), static_cast<int32_t>(day));
}

/**
 * Assembles a UTCTimestamp's milliseconds-since-epoch from a precomputed day
 * count and the time-of-day portion ("HH:MM:SS[.sss]") at data + 9.
 * @param data UTCTimestamp bytes; must have at least sizeof(uint64_t) readable
 *             bytes beyond the first 9 (for the SWAR time parse)
 * @param length 17 (no milliseconds) or 21 (with milliseconds)
 * @param days days since the Unix epoch for the timestamp's date
 * @return milliseconds since the Unix epoch, or -1 on a bad time/length
 */
[[nodiscard]] inline int64_t timestampMillisFromDays(const uint8_t* data, const uint32_t length, const int64_t days)
{
    uint64_t time = 0;
    std::memcpy(&time, data + 9, sizeof(time));
    time -= 0x30303a30303a3030ull;
    const uint32_t hours = (time & 0xff) * 10 + ((time >> 8) & 0xff);
    const uint32_t mins  = (time >> 24 & 0xff) * 10 + (time >> 32 & 0xff);
    const uint32_t secs  = (time >> 48 & 0xff) * 10 + (time >> 56);
    if (hours > 23 || mins > 59 || secs > 59)
    {
        return -1;
    }
    auto millis = days * MillisPerDay + static_cast<int64_t>((hours * 3'600 + mins * 60 + secs) * 1000);
    if (length == UTCTimestampShortLength)
    {
        return millis;
    }
    if (length == UTCTimestampLength)
    {
        time = 0;
        std::memcpy(&time, data + UTCTimestampShortLength, 4);
        time -= 0x3030302e;
        millis += static_cast<int64_t>((time >> 24) + (time >> 16 & 0xff) * 10 + (time >> 8 & 0xff) * 100);
        return millis;
    }
    return -1;
}

/**
 * Parses a FIX UTCTimestamp ("YYYYMMDD-HH:MM:SS" or "YYYYMMDD-HH:MM:SS.sss")
 * into milliseconds since the Unix epoch.
 * @param data UTCTimestamp bytes; must have at least sizeof(uint64_t)
 *             readable bytes beyond the first 8 (for the SWAR date parse)
 * @param length 17 (no milliseconds) or 21 (with milliseconds)
 * @return milliseconds since the Unix epoch, or -1 if length is neither 17 nor 21
 */
[[nodiscard]] inline int64_t dateTimeToEpochUTC(const uint8_t* data, const uint32_t length)
{
    if (length < UTCTimestampShortLength)
    {
        return -1;
    }
    const auto days = dateToEpochDays(data);
    if (days < 0)
    {
        return -1;
    }
    return timestampMillisFromDays(data, length, days);
}

/**
 * Parses a FIX UTCTimeOnly ("HH:MM:SS" or "HH:MM:SS.sss")
 * into milliseconds since midnight.
 * @param data UTCTimeOnly bytes; must have at least sizeof(uint64_t) readable bytes
 * @param length 8 (no milliseconds) or 12 (with milliseconds)
 * @return milliseconds since midnight, or -1 if length is invalid
 */
[[nodiscard]] inline int64_t timeOnlyToMillis(const uint8_t* data, const uint32_t length)
{
    if (length < UTCTimeOnlyShortLength)
    {
        return -1;
    }
    uint64_t time = 0;
    std::memcpy(&time, data, sizeof(time));
    time -= 0x30303a30303a3030ull;
    const auto hours = (time & 0xff) * 10 + ((time >> 8) & 0xff);
    const auto mins  = (time >> 24 & 0xff) * 10 + (time >> 32 & 0xff);
    const auto secs  = (time >> 48 & 0xff) * 10 + (time >> 56);
    if (hours > 23 || mins > 59 || secs > 59)
    {
        return -1;
    }
    auto millis = static_cast<int64_t>((hours * 3'600 + mins * 60 + secs) * 1000);
    if (length == UTCTimeOnlyShortLength)
    {
        return millis;
    }
    if (length == UTCTimeOnlyLength)
    {
        time = 0;
        std::memcpy(&time, data + UTCTimeOnlyShortLength, 4);
        time -= 0x3030302e;
        millis += static_cast<int64_t>((time >> 24) + (time >> 16 & 0xff) * 10 + (time >> 8 & 0xff) * 100);
        return millis;
    }
    return -1;
}

/**
 * Parses a FIX UTCDateOnly ("YYYYMMDD") into milliseconds since the Unix epoch (midnight UTC).
 * @param data UTCDateOnly bytes; must have at least sizeof(uint64_t) readable bytes
 * @param length must be 8
 * @return milliseconds since the Unix epoch at midnight UTC, or -1 if length is invalid
 */
[[nodiscard]] inline int64_t dateOnlyToEpochUTC(const uint8_t* data, const uint32_t length)
{
    if (length != UTCDateOnlyLength)
    {
        return -1;
    }
    const auto days = dateToEpochDays(data);
    return days < 0 ? -1 : days * MillisPerDay;
}

/**
 * Splits a value into its eight decimal digits with SWAR arithmetic.
 * @param value value to convert, below 100'000'000
 * @return the digits 0-9 (not ASCII), one per byte, most significant in the lowest byte
 */
[[nodiscard]] constexpr uint64_t eightDigits(const uint32_t value)
{
    // Two halves of four digits, then four pairs, then eight digits.
    const uint64_t halves = value / 10'000 | static_cast<uint64_t>(value % 10'000) << 32;
    const uint64_t hundreds = halves * 10'486 >> 20 & 0x0000007F0000007FULL;
    const uint64_t pairs = hundreds | (halves - 100 * hundreds) << 16;
    const uint64_t tens = pairs * 103 >> 10 & 0x000F000F000F000FULL;
    return tens | (pairs - 10 * tens) << 8;
}

/**
 * Writes value as exactly eight zero-padded decimal digits.
 * @param value value to convert, below 100'000'000
 * @param dst destination buffer, must have 8 writable bytes
 */
inline void writeEightDigits(const uint32_t value, uint8_t* dst)
{
    const uint64_t text = eightDigits(value) | AsciiZeros;
    std::memcpy(dst, &text, sizeof(text));
}

/**
 * Writes the decimal ASCII representation of value (no leading zeros, "0" for
 * zero) into data starting at offset.
 * Where data has room, eight bytes are written whatever the number of digits.
 * @param value value to convert
 * @param data destination buffer
 * @param offset byte offset within data at which to write
 * @return number of digits written
 */
inline size_t uint32ToAscii(const uint32_t value, std::span<uint8_t> data, const size_t offset)
{
    constexpr uint32_t EightDigitLimit = 100'000'000;
    if (value >= EightDigitLimit) [[unlikely]]
    {
        const uint32_t high = value / EightDigitLimit;
        const size_t length = uint32ToAscii(high, data, offset);
        writeEightDigits(value - high * EightDigitLimit, data.data() + offset + length);
        return length + 8;
    }
    const uint64_t digits = eightDigits(value);
    // The set bit keeps the last digit of a zero.
    const auto leadingZeros = static_cast<uint32_t>(std::countr_zero(digits | 1ULL << 56)) >> 3;
    const uint64_t text = (digits | AsciiZeros) >> (8 * leadingZeros);
    const size_t length = sizeof(text) - leadingZeros;
    if (offset + sizeof(text) <= data.size()) [[likely]]
    {
        std::memcpy(data.data() + offset, &text, sizeof(text));
    }
    else
    {
        std::memcpy(data.data() + offset, &text, length);
    }
    return length;
}

/**
 * Writes the decimal ASCII representation of value into data starting at
 * offset, with a leading '-' for negative values.
 * @param value value to convert
 * @param data destination buffer
 * @param offset byte offset within data at which to write
 * @return number of bytes written, including the leading '-' if present
 */
inline size_t int32ToAscii(const int32_t value, std::span<uint8_t> data, const size_t offset)
{
    if (value < 0)
    {
        data[offset] = '-';
        const auto magnitude = static_cast<uint32_t>(-static_cast<int64_t>(value));
        return 1 + uint32ToAscii(magnitude, data, offset + 1);
    }
    return uint32ToAscii(static_cast<uint32_t>(value), data, offset);
}

/**
 * Writes the decimal ASCII representation of value (no leading zeros, "0" for
 * zero) into data starting at offset.
 * @param value value to convert
 * @param data destination buffer
 * @param offset byte offset within data at which to write
 * @return number of digits written
 */
inline size_t uint64ToAscii(const uint64_t value, std::span<uint8_t> data, const size_t offset)
{
    if (value <= UINT32_MAX)
    {
        return uint32ToAscii(static_cast<uint32_t>(value), data, offset);
    }

    constexpr uint64_t EightDigitLimit = 100'000'000;
    const uint64_t high = value / EightDigitLimit;
    const size_t length = uint64ToAscii(high, data, offset);
    writeEightDigits(static_cast<uint32_t>(value - high * EightDigitLimit), data.data() + offset + length);
    return length + 8;
}

/**
 * Writes the decimal ASCII representation of value into data starting at
 * offset, with a leading '-' for negative values.
 * @param value value to convert
 * @param data destination buffer
 * @param offset byte offset within data at which to write
 * @return number of bytes written, including the leading '-' if present
 */
inline size_t int64ToAscii(const int64_t value, std::span<uint8_t> data, const size_t offset)
{
    if (value < 0)
    {
        data[offset] = '-';
        const uint64_t magnitude = uint64_t{0} - static_cast<uint64_t>(value);
        return 1 + uint64ToAscii(magnitude, data, offset + 1);
    }
    return uint64ToAscii(static_cast<uint64_t>(value), data, offset);
}

/**
 * Writes the decimal ASCII representation of mantissa * 10^exponent into data
 * starting at offset, with a leading '-' for negative mantissas and a '.'
 * inserted according to exponent (e.g. mantissa=12345, exponent=-2 writes
 * "123.45"; mantissa=1, exponent=-3 writes "0.001"; mantissa=123, exponent=2
 * writes "12300").
 * @param mantissa signed mantissa
 * @param exponent power-of-ten exponent, <= 0 inserts a decimal point,
 *                  > 0 appends trailing zeros
 * @param data destination buffer
 * @param offset byte offset within data at which to write
 * @return number of bytes written
 */
inline size_t fixedDecimalToAscii(const int64_t mantissa,
                                  const int32_t exponent,
                                  std::span<uint8_t> data,
                                  const size_t offset)
{
    size_t pos = offset;
    auto magnitude = static_cast<uint64_t>(mantissa);
    if (mantissa < 0)
    {
        data[pos++] = '-';
        magnitude = uint64_t{0} - static_cast<uint64_t>(mantissa);
    }
    if (magnitude == 0)
    {
        data[pos++] = '0';
        return pos - offset;
    }

    if (exponent == -8)
    {   // FixedDecimal's scale: the fraction is always eight digits
        constexpr uint64_t Scale = 100'000'000;
        const uint64_t whole = magnitude / Scale;
        pos += uint64ToAscii(whole, data, pos);
        data[pos++] = '.';
        writeEightDigits(static_cast<uint32_t>(magnitude - whole * Scale), data.data() + pos);
        return pos + 8 - offset;
    }

    uint8_t digits[20];
    const size_t digitCount = uint64ToAscii(magnitude, digits, 0);

    if (exponent >= 0)
    {
        std::memcpy(data.data() + pos, digits, digitCount);
        pos += digitCount;
        std::memset(data.data() + pos, '0', static_cast<size_t>(exponent));
        pos += static_cast<size_t>(exponent);
        return pos - offset;
    }

    const auto fracDigits = static_cast<size_t>(-exponent);
    if (digitCount > fracDigits)
    {
        const size_t intDigits = digitCount - fracDigits;
        std::memcpy(data.data() + pos, digits, intDigits);
        pos += intDigits;
        data[pos++] = '.';
        std::memcpy(data.data() + pos, digits + intDigits, fracDigits);
        pos += fracDigits;
    }
    else
    {
        data[pos++] = '0';
        data[pos++] = '.';
        const size_t leadingZeros = fracDigits - digitCount;
        std::memset(data.data() + pos, '0', leadingZeros);
        pos += leadingZeros;
        std::memcpy(data.data() + pos, digits, digitCount);
        pos += digitCount;
    }
    return pos - offset;
}

/**
 * Writes value as exactly Width decimal digits, zero-padded, e.g.
 * writeFixedDigits<4>(7, dst) writes "0007".
 * @tparam Width number of digits to write
 * @param value value to convert; truncated to its low Width decimal digits
 * @param dst destination buffer, must have Width writable bytes
 */
template <int Width>
void writeFixedDigits(uint32_t value, uint8_t* dst)
{
    for (int i = Width - 1; i >= 0; --i)
    {
        const uint32_t next = fastDivide<10>(value);
        dst[i] = static_cast<uint8_t>('0' + (value - next * 10));
        value = next;
    }
}

/**
 * Writes "YYYYMMDD-" (9 bytes) for the given day number (days since 1970-01-01),
 * the inverse of daysSince1970.
 * @param days days since 1970-01-01
 * @param dst destination buffer, must have 9 writable bytes
 */
inline void writeDatePrefix(const int64_t days, uint8_t* dst)
{
    const int64_t z = days + 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const auto doe = static_cast<uint64_t>(z - era * 146097);
    const uint64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const uint64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const uint64_t mp = (5 * doy + 2) / 153;
    const uint64_t day = doy - (153 * mp + 2) / 5 + 1;
    const uint64_t month = mp + (mp < 10 ? 3ULL : static_cast<uint64_t>(-9));
    const int64_t year = static_cast<int64_t>(yoe) + era * 400 + (month <= 2 ? 1 : 0);
    writeFixedDigits<4>(static_cast<uint32_t>(year), dst);
    writeFixedDigits<2>(static_cast<uint32_t>(month), dst + 4);
    writeFixedDigits<2>(static_cast<uint32_t>(day), dst + 6);
    dst[8] = '-';
}

/**
 * Writes "HH:MM:SS.sss" (12 bytes) for the given time of day in milliseconds.
 * @param msOfDay milliseconds since midnight, 0-86'399'999
 * @param dst destination buffer, must have 12 writable bytes
 */
inline void writeTimeOfDay(const uint32_t msOfDay, uint8_t* dst)
{
    const uint32_t seconds = msOfDay / 1'000;
    const uint32_t minutes = seconds / 60;
    const uint32_t hours = minutes / 60;
    // "00HHMMSS" without the first two digits, then spread out to make room for the colons.
    const uint64_t digits =
        eightDigits(hours * 10'000 + (minutes - hours * 60) * 100 + (seconds - minutes * 60)) >> 16;
    const uint64_t time = (digits & 0xFFFF) | (digits & 0xFFFF0000ULL) << 8 | (digits & 0xFFFF00000000ULL) << 16 |
        0x30303A30303A3030ULL;
    std::memcpy(dst, &time, sizeof(time));
    // "00000sss": the last four, whose first is always 0 and becomes the point.
    const uint32_t millis = static_cast<uint32_t>(eightDigits(msOfDay - seconds * 1'000) >> 32) | 0x3030302EU;
    std::memcpy(dst + sizeof(time), &millis, sizeof(millis));
}

/**
 * Writes "YYYYMMDD" (8 bytes) for the given date.
 * @param days days since 1970-01-01
 * @param dst destination buffer, must have 8 writable bytes
 */
inline void writeDateOnly(const int64_t days, uint8_t* dst)
{
    const int64_t z = days + 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const auto doe = static_cast<uint64_t>(z - era * 146097);
    const uint64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const uint64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const uint64_t mp = (5 * doy + 2) / 153;
    const uint64_t day = doy - (153 * mp + 2) / 5 + 1;
    const uint64_t month = mp + (mp < 10 ? 3ULL : static_cast<uint64_t>(-9));
    const int64_t year = static_cast<int64_t>(yoe) + era * 400 + (month <= 2 ? 1 : 0);

    writeFixedDigits<4>(static_cast<uint32_t>(year), dst);
    writeFixedDigits<2>(static_cast<uint32_t>(month), dst + 4);
    writeFixedDigits<2>(static_cast<uint32_t>(day), dst + 6);
}

/**
 * Parses a FIX UTCTimestamp ("YYYYMMDD-HH:MM:SS" or "YYYYMMDD-HH:MM:SS.sss").
 * @param dateTime UTCTimestamp string
 * @return time since the Unix epoch, or -1ms if dateTime has an unsupported length
 */
[[nodiscard]] inline std::chrono::milliseconds dateTimeToEpochUTC(const std::string_view dateTime)
{
    const auto data = reinterpret_cast<const uint8_t*>(dateTime.data());
    return std::chrono::milliseconds{dateTimeToEpochUTC(data, static_cast<uint32_t>(dateTime.length()))};
}

/**
 * Maps a FIX field's string code to the corresponding enum value by delegating
 * to the enum's generated from() helper. The dummy Enum{} argument selects
 * the right overload through argument-dependent lookup, keeping this lookup
 * generic over any generated enum.
 * @tparam Enum scoped enum type with a generated from() helper
 * @param code string code to look up
 * @return the matching enum value, or Enum::Null if code is not found
 */
template <typename Enum>
[[nodiscard]] constexpr Enum find(const std::string_view code)
{
    return from(code, Enum{});
}

}

#endif //SIMD_FIX_CONVERSIONS_HPP
