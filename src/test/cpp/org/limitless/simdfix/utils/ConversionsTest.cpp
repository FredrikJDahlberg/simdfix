//
// Created by Fredrik Dahlberg on 2026-04-27.
//

#include <array>
#include <chrono>
#include <cstdio>
#include <limits>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "org/limitless/simdfix/utils/Conversions.hpp"

namespace org::limitless::simdfix::decoder {

// Values around every power of ten, and random ones of every size.
[[nodiscard]] static std::vector<uint64_t> numbersOfEveryLength()
{
    std::vector<uint64_t> values{0, std::numeric_limits<uint32_t>::max(), std::numeric_limits<uint64_t>::max()};
    for (const auto power : utils::PowersOf10_64)
    {
        values.insert(values.end(), {power - 1, power, power + 1, power * 9 / 10 * 10});
    }
    std::mt19937_64 random{11};
    for (int i = 0; i < 20'000; ++i)
    {
        values.push_back(random() >> (random() % 64));
    }
    return values;
}

// Written into a buffer of exactly the number's size, so that ASan sees a write
// past it, and into one with room, where eight bytes may be written at once.
template <typename Write>
static void expectWrites(const std::string& expected, Write write)
{
    for (const size_t room : {size_t{0}, size_t{1}, size_t{16}})
    {
        std::vector<uint8_t> buffer(expected.size() + room, '#');
        const auto length = write(std::span<uint8_t>{buffer});
        ASSERT_EQ(expected, std::string(buffer.begin(), buffer.begin() + length)) << "room " << room;
    }
}

TEST(Conversions, NumbersOfEveryLengthToAscii)
{
    for (const auto value : numbersOfEveryLength())
    {
        ASSERT_NO_FATAL_FAILURE(expectWrites(std::to_string(value),
            [&](const std::span<uint8_t> data) { return utils::uint64ToAscii(value, data, 0); }));
        const auto low = static_cast<uint32_t>(value);
        ASSERT_NO_FATAL_FAILURE(expectWrites(std::to_string(low),
            [&](const std::span<uint8_t> data) { return utils::uint32ToAscii(low, data, 0); }));
        const auto negative = static_cast<int64_t>(value >> 1) * -1;
        ASSERT_NO_FATAL_FAILURE(expectWrites(std::to_string(negative),
            [&](const std::span<uint8_t> data) { return utils::int64ToAscii(negative, data, 0); }));

        // FixedDecimal's scale: at least one digit, a point and eight digits, but a bare 0 for zero.
        auto digits = std::to_string(value >> 1);
        digits.insert(0, digits.size() < 9 ? 9 - digits.size() : 0, '0');
        const auto decimal = value >> 1 == 0 ? "0" : digits.substr(0, digits.size() - 8) + "." + digits.substr(digits.size() - 8);
        ASSERT_NO_FATAL_FAILURE(expectWrites(decimal, [&](const std::span<uint8_t> data)
            { return utils::fixedDecimalToAscii(static_cast<int64_t>(value >> 1), -8, data, 0); }));
    }
}

TEST(Conversions, EveryTimeOfDay)
{
    // Every second of the day, with every millisecond along the way.
    for (uint32_t second = 0; second < 86'400; ++second)
    {
        const uint32_t millis = second % 1'000;
        std::array<uint8_t, utils::UTCTimeOnlyLength + 1> buffer{};
        utils::writeTimeOfDay(second * 1'000 + millis, buffer.data());
        char expected[32];
        std::snprintf(expected, sizeof(expected), "%02u:%02u:%02u.%03u", second / 3'600, second / 60 % 60,
            second % 60, millis);
        ASSERT_STREQ(expected, reinterpret_cast<const char*>(buffer.data()));
    }
}

TEST(Conversions, IsDigitsChecksEveryByte)
{
    for (uint32_t length = 1; length <= 20; ++length)
    {
        for (uint32_t bad = 0; bad < 24; ++bad)
        {
            for (const char byte : {'x', '/', ':', '\x01'})
            {
                std::string text(24, '7');
                text[bad] = byte;
                EXPECT_EQ(bad >= length, utils::isDigits(reinterpret_cast<const uint8_t*>(text.data()), length))
                    << "length " << length << ", bad byte at " << bad;
            }
        }
    }
}

TEST(Parse, AsciiToDecimal)
{
    // asciiToUint64 reads 8 bytes regardless of length, so inputs need padding.
    {
        constexpr uint8_t value[] = { '1', '2', '3', '4', 0, 0, 0, 0 };
        ASSERT_EQ(1234ULL, utils::asciiToUint64(0, value, 4, true));
    }
    {
        constexpr uint8_t value[] = { '3', '4', '5', 0, 0, 0, 0, 0 };
        ASSERT_EQ(12345ULL, utils::asciiToUint64(12, value, 3, true));
    }
    {
        const auto value = reinterpret_cast<const uint8_t*>("12345678901234");
        ASSERT_EQ(1234ULL, utils::asciiToUint64(0, value, 4, true));
    }
}

TEST(Parse, BinaryToDecimal)
{
    // binaryToDecimal reads 8 bytes regardless of length, so inputs need padding.
    {
        constexpr uint8_t value[]= { 1, 2, 3, 4, 0, 0, 0, 0 };
        ASSERT_EQ(1234ULL, utils::asciiToUin32(0, value, 4));
    }
    {
        constexpr uint8_t value[]= { 3, 4, 5, 0, 0, 0, 0, 0 };
        ASSERT_EQ(12345ULL, utils::asciiToUin32(12, value, 3));
    }
}

TEST(Parse, AsciiToInt32)
{
    const auto check = [](const std::string_view text, const int32_t expected)
    {
        ASSERT_EQ(expected, utils::asciiToInt32(reinterpret_cast<const uint8_t*>(text.data()), static_cast<uint32_t>(text.size()))) << "text=" << text;
    };

    check("0\0\0\0\0\0\0\0", 0);
    check("1\0\0\0\0\0\0\0", 1);
    check("9\0\0\0\0\0\0\0", 9);
    check("10\0\0\0\0\0\0", 10);
    check("12345678", 12345678);
    check("2147483647", 2147483647);
    check("-1\0\0\0\0\0\0", -1);
    check("-9\0\0\0\0\0\0", -9);
    check("-10\0\0\0\0\0", -10);
    check("-12345678", -12345678);
    check("-2147483648", -2147483648);
}

TEST(Time, DateTimeToEpochUTC)
{
    // epoch reference point
    EXPECT_EQ(0LL,             utils::dateTimeToEpochUTC("19700101-00:00:00.000").count());
    EXPECT_EQ(1767225600000LL, utils::dateTimeToEpochUTC("20260101-00:00:00.000").count());
    EXPECT_EQ(1767269594000LL, utils::dateTimeToEpochUTC("20260101-12:13:14.000").count());
    EXPECT_EQ(1780835696000LL, utils::dateTimeToEpochUTC("20260607-12:34:56").count());
    EXPECT_EQ(1780835696123LL, utils::dateTimeToEpochUTC("20260607-12:34:56.123").count());
    EXPECT_EQ(1781515800500LL, utils::dateTimeToEpochUTC("20260615-09:30:00.500").count());

    // leap day and century leap year (2000 is divisible by 400)
    EXPECT_EQ(951825600000LL,  utils::dateTimeToEpochUTC("20000229-12:00:00.000").count());
    EXPECT_EQ(946684800000LL,  utils::dateTimeToEpochUTC("20000101-00:00:00.000").count());

    // day after Feb 29th differs between a leap year (2020) and a non-leap year (2021)
    EXPECT_EQ(1582934400000LL, utils::dateTimeToEpochUTC("20200229-00:00:00.000").count());
    EXPECT_EQ(1583020800000LL, utils::dateTimeToEpochUTC("20200301-00:00:00.000").count());
    EXPECT_EQ(1614556800000LL, utils::dateTimeToEpochUTC("20210301-00:00:00.000").count());

    // year boundary spanning into a leap year
    EXPECT_EQ(1704067199999LL, utils::dateTimeToEpochUTC("20231231-23:59:59.999").count());
    EXPECT_EQ(1704067200000LL, utils::dateTimeToEpochUTC("20240101-00:00:00.000").count());

    // far future date
    EXPECT_EQ(4102444799999LL, utils::dateTimeToEpochUTC("20991231-23:59:59.999").count());
}

TEST(Time, DateTimeToEpochUTCInvalidLength)
{
    EXPECT_EQ(-1, utils::dateTimeToEpochUTC("").count());
    EXPECT_EQ(-1, utils::dateTimeToEpochUTC("20260607-12:34:56.12").count()); // one char short, 20 chars
}

TEST(Time, DateTimeToEpochUTCInvalidContent)
{
    EXPECT_EQ(-1, utils::dateTimeToEpochUTC("20260007-12:34:56.000").count()); // month 0
    EXPECT_EQ(-1, utils::dateTimeToEpochUTC("20261307-12:34:56.000").count()); // month 13
    EXPECT_EQ(-1, utils::dateTimeToEpochUTC("20260600-12:34:56.000").count()); // day 0
    EXPECT_EQ(-1, utils::dateTimeToEpochUTC("20260632-12:34:56.000").count()); // day 32
    EXPECT_EQ(-1, utils::dateTimeToEpochUTC("20260607-24:34:56.000").count()); // hour 24
    EXPECT_EQ(-1, utils::dateTimeToEpochUTC("20260607-12:60:56.000").count()); // minute 60
    EXPECT_EQ(-1, utils::dateTimeToEpochUTC("20260607-12:34:60.000").count()); // second 60
    EXPECT_EQ(-1, utils::dateTimeToEpochUTC("20260607-24:34:56").count());     // hour 24 short form
    EXPECT_EQ(-1, utils::dateTimeToEpochUTC("20260607-12:60:56").count());     // minute 60 short form
    EXPECT_EQ(-1, utils::dateTimeToEpochUTC("20260607-12:34:60").count());     // second 60 short form
}

TEST(Time, TimeOnlyToMillis)
{
    const auto check = [](const std::string_view input, const int64_t expected)
    {
        const auto data = reinterpret_cast<const uint8_t*>(input.data());
        EXPECT_EQ(expected, utils::timeOnlyToMillis(data, static_cast<uint32_t>(input.length()))) << "input=" << input;
    };

    check("00:00:00", 0);
    check("00:00:01", 1'000);
    check("00:01:00", 60'000);
    check("01:00:00", 3'600'000);
    check("12:34:56", 45'296'000);
    check("23:59:59", 86'399'000);
    check("12:34:56.789", 45'296'789);
    check("00:00:00.001", 1);
    check("23:59:59.999", 86'399'999);
}

TEST(Time, TimeOnlyToMillisInvalidLength)
{
    const auto data = reinterpret_cast<const uint8_t*>("12:34");
    EXPECT_EQ(-1, utils::timeOnlyToMillis(data, 5));
    EXPECT_EQ(-1, utils::timeOnlyToMillis(data, 0));
}

TEST(Time, TimeOnlyToMillisInvalidContent)
{
    const auto check = [](const std::string_view input)
    {
        const auto data = reinterpret_cast<const uint8_t*>(input.data());
        EXPECT_EQ(-1, utils::timeOnlyToMillis(data, static_cast<uint32_t>(input.length()))) << "input=" << input;
    };

    check("24:00:00");     // hour 24
    check("12:60:00");     // minute 60
    check("12:34:60");     // second 60
    check("24:00:00.000"); // hour 24 with millis
    check("12:60:00.000"); // minute 60 with millis
    check("12:34:60.000"); // second 60 with millis
}

TEST(Time, DateOnlyToEpochUTC)
{
    const auto check = [](const std::string_view input, const int64_t expected)
    {
        const auto data = reinterpret_cast<const uint8_t*>(input.data());
        EXPECT_EQ(expected, utils::dateOnlyToEpochUTC(data, static_cast<uint32_t>(input.length()))) << "input=" << input;
    };

    check("19700101", 0);
    check("20260101", 1'767'225'600'000);
    check("20260607", 1'780'790'400'000);
    check("20000229", 951'782'400'000);
    check("20240101", 1'704'067'200'000);
}

TEST(Time, DateOnlyToEpochUTCInvalidLength)
{
    const auto data = reinterpret_cast<const uint8_t*>("2026010");
    EXPECT_EQ(-1, utils::dateOnlyToEpochUTC(data, 7));
    EXPECT_EQ(-1, utils::dateOnlyToEpochUTC(data, 9));
}

TEST(Time, DateOnlyToEpochUTCInvalidContent)
{
    const auto check = [](const std::string_view input)
    {
        const auto data = reinterpret_cast<const uint8_t*>(input.data());
        EXPECT_EQ(-1, utils::dateOnlyToEpochUTC(data, static_cast<uint32_t>(input.length()))) << "input=" << input;
    };

    check("20260001"); // month 0
    check("20261301"); // month 13
    check("20260600"); // day 0
    check("20260632"); // day 32
}

TEST(Encode, Uint32ToAscii)
{
    const auto check = [](const uint32_t value, const std::string_view expected)
    {
        std::array<uint8_t, 16> buffer{};
        const auto length = utils::uint32ToAscii(value, buffer, 0);
        ASSERT_EQ(expected.size(), length) << "value=" << value << " expected = " << expected;
        EXPECT_EQ(expected, (std::string_view{reinterpret_cast<const char*>(buffer.data()), length})) << "value=" << value;
    };

    check(0, "0");
    check(1, "1");
    check(9, "9");
    check(10, "10");
    check(99, "99");
    check(100, "100");
    check(999, "999");
    check(1000, "1000");
    check(9999, "9999");
    check(10000, "10000");
    check(99999, "99999");
    check(100000, "100000");
    check(123456789, "123456789");
    check(4294967294, "4294967294");
    check(4294967295, "4294967295");
}

TEST(Encode, Uint32ToAsciiOffset)
{
    std::array<uint8_t, 16> buffer{};
    buffer[0] = 'X';
    const auto length = utils::uint32ToAscii(42, buffer, 1);
    ASSERT_EQ(2U, length);
    EXPECT_EQ((std::string_view{reinterpret_cast<const char*>(buffer.data()), 3}), "X42");
}

TEST(Encode, Int32ToAscii)
{
    const auto check = [](const int32_t value, const std::string_view expected)
    {
        std::array<uint8_t, 16> buffer{};
        const auto length = utils::int32ToAscii(value, buffer, 0);
        ASSERT_EQ(expected.size(), length) << "value=" << value << " expected = " << expected;
        EXPECT_EQ(expected, (std::string_view{reinterpret_cast<const char*>(buffer.data()), length})) << "value=" << value;
    };

    check(0, "0");
    check(1, "1");
    check(9, "9");
    check(10, "10");
    check(99999, "99999");
    check(100000, "100000");
    check(2147483647, "2147483647");
    check(-1, "-1");
    check(-9, "-9");
    check(-10, "-10");
    check(-99999, "-99999");
    check(-100000, "-100000");
    check(-2147483647, "-2147483647");
    check(-2147483648, "-2147483648");
}

TEST(Encode, Int32ToAsciiOffset)
{
    std::array<uint8_t, 16> buffer{};
    buffer[0] = 'X';
    const auto length = utils::int32ToAscii(-42, buffer, 1);
    ASSERT_EQ(3U, length);
    EXPECT_EQ((std::string_view{reinterpret_cast<const char*>(buffer.data()), 4}), "X-42");
}

TEST(Encode, Uint64ToAscii)
{
    const auto check = [](const uint64_t value, const std::string_view expected)
    {
        std::array<uint8_t, 24> buffer{};
        const auto length = utils::uint64ToAscii(value, buffer, 0);
        ASSERT_EQ(expected.size(), length) << "value=" << value << " expected = " << expected;
        EXPECT_EQ(expected, (std::string_view{reinterpret_cast<const char*>(buffer.data()), length})) << "value=" << value;
    };

    check(0, "0");
    check(1, "1");
    check(9, "9");
    check(10, "10");
    check(99, "99");
    check(100, "100");
    check(999, "999");
    check(9999, "9999");
    check(99999, "99999");
    check(123456789, "123456789");
    check(4294967294, "4294967294");
    check(4294967295, "4294967295");
    check(4294967296, "4294967296");
    check(999999999999999999ULL, "999999999999999999");
    check(1000000000000000000ULL, "1000000000000000000");
    check(18446744073709551614ULL, "18446744073709551614");
    check(18446744073709551615ULL, "18446744073709551615");
}

TEST(Encode, Uint64ToAsciiOffset)
{
    std::array<uint8_t, 24> buffer{};
    buffer[0] = 'X';
    const auto length = utils::uint64ToAscii(42, buffer, 1);
    ASSERT_EQ(2U, length);
    EXPECT_EQ((std::string_view{reinterpret_cast<const char*>(buffer.data()), 3}), "X42");
}

TEST(Encode, Int64ToAscii)
{
    const auto check = [](const int64_t value, const std::string_view expected)
    {
        std::array<uint8_t, 24> buffer{};
        const auto length = utils::int64ToAscii(value, buffer, 0);
        ASSERT_EQ(expected.size(), length) << "value=" << value << " expected = " << expected;
        EXPECT_EQ(expected, (std::string_view{reinterpret_cast<const char*>(buffer.data()), length})) << "value=" << value;
    };

    check(0, "0");
    check(1, "1");
    check(9, "9");
    check(10, "10");
    check(99999, "99999");
    check(100000, "100000");
    check(9223372036854775807LL, "9223372036854775807");
    check(-1, "-1");
    check(-9, "-9");
    check(-10, "-10");
    check(-99999, "-99999");
    check(-100000, "-100000");
    check(-9223372036854775807LL, "-9223372036854775807");
    check(-9223372036854775807LL - 1, "-9223372036854775808");
}

TEST(Encode, Int64ToAsciiOffset)
{
    std::array<uint8_t, 24> buffer{};
    buffer[0] = 'X';
    const auto length = utils::int64ToAscii(-42, buffer, 1);
    ASSERT_EQ(3U, length);
    EXPECT_EQ((std::string_view{reinterpret_cast<const char*>(buffer.data()), 4}), "X-42");
}

TEST(Encode, FixedDecimalToAscii)
{
    const auto check = [](const int64_t mantissa, const int32_t exponent, const std::string_view expected)
    {
        std::array<uint8_t, 24> buffer{};
        const auto length = utils::fixedDecimalToAscii(mantissa, exponent, buffer, 0);
        ASSERT_EQ(expected.size(), length) << "mantissa=" << mantissa << " exponent=" << exponent;
        EXPECT_EQ(expected, (std::string_view{reinterpret_cast<const char*>(buffer.data()), length}))
            << "mantissa=" << mantissa << " exponent=" << exponent;
    };

    check(0, 0, "0");
    check(0, -2, "0");
    check(123, 0, "123");
    check(123, 2, "12300");
    check(12345, -2, "123.45");
    check(1, -3, "0.001");
    check(100, -2, "1.00");
    check(-12345, -2, "-123.45");
    check(-1, -3, "-0.001");
    check(-100, -2, "-1.00");
}

}
