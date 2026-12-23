//
// Created by Fredrik Dahlberg on 2026-06-14.
//

#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "org/limitless/simdfix/generated/messages/FixMessageDecoders.hpp"
#include "../../../../../../main/cpp/org/limitless/simdfix/detail/parser/FieldDecoder.hpp"
#include "org/limitless/simdfix/generated/messages/FixTypes.hpp"
#include "org/limitless/simdfix/utils/Conversions.hpp"

namespace org::limitless::simdfix::decoder {

using namespace org::limitless::simdfix::generated::config;
using namespace org::limitless::simdfix::generated::messages;
using namespace org::limitless::simdfix::detail::parser;

#define SOH "\x01"

TEST(FieldDecoder, GetInt32)
{
    const auto logout = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=62" SOH "35=5" SOH "49=Buyer" SOH "56=Seller" SOH "34=100101" SOH "52=10:11:12.123" SOH
        "9999=-12345" SOH "10=004" SOH);

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    auto [processed, status] = decoder.parse(logout);
    ASSERT_EQ(Result::Success, status);

    const auto fields = decoder.fields();
    std::vector<uint16_t> tags(fields.size());
    for (size_t i = 0; i < fields.size(); ++i)
    {
        tags[i] = fields[i].m_tag;
    }

    FieldDecoder field{logout, fields, tags, static_cast<int32_t>(fields.size())};

    const auto negative = field.getInt32<9999, false, RecordType::Message>().value_or(0);
    const auto positive = field.getInt32<34, false, RecordType::Message>().value_or(0);
    EXPECT_EQ(-12345, negative);
    EXPECT_EQ(100101, positive);
}

TEST(FieldDecoder, GetFixedDecimal)
{
    const auto logout = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=73" SOH "35=5" SOH "49=Buyer" SOH "56=Seller" SOH "34=100101" SOH "52=10:11:12.123" SOH
        "9999=123.45" SOH "9998=-0.01" SOH "10=020" SOH);

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    auto [processed, status] = decoder.parse(logout);
    ASSERT_EQ(Result::Success, status);

    const auto fields = decoder.fields();
    std::vector<uint16_t> tags(fields.size());
    for (size_t i = 0; i < fields.size(); ++i)
    {
        tags[i] = fields[i].m_tag;
    }

    FieldDecoder field{logout, fields, tags, static_cast<int32_t>(fields.size())};

    const auto positive = field.getFixedDecimal<9999, false, RecordType::Message>().value_or(utils::FixedDecimal{});
    const auto negative = field.getFixedDecimal<9998, false, RecordType::Message>().value_or(utils::FixedDecimal{});
    EXPECT_EQ(utils::FixedDecimal(12345, -2), positive);
    EXPECT_EQ(utils::FixedDecimal(-1, -2), negative);
}

TEST(FieldDecoder, GetFixedDecimalLong)
{
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=86" SOH "35=5" SOH "49=Buyer" SOH "56=Seller" SOH "34=100101" SOH "52=10:11:12.123" SOH
        "9999=123456.789012" SOH "9998=-1234.56789" SOH "10=213" SOH);

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    auto [processed, status] = decoder.parse(message);
    ASSERT_EQ(Result::Success, status);

    const auto fields = decoder.fields();
    std::vector<uint16_t> tags(fields.size());
    for (size_t i = 0; i < fields.size(); ++i)
    {
        tags[i] = fields[i].m_tag;
    }

    FieldDecoder field{message, fields, tags, static_cast<int32_t>(fields.size())};

    const auto positive = field.getFixedDecimal<9999, false, RecordType::Message>().value_or(utils::FixedDecimal{});
    const auto negative = field.getFixedDecimal<9998, false, RecordType::Message>().value_or(utils::FixedDecimal{});
    EXPECT_EQ(utils::FixedDecimal(123456789012LL, -6), positive);
    EXPECT_EQ(utils::FixedDecimal(-123456789LL, -5), negative);
}

TEST(FieldDecoder, GetFixedDecimalInvalidValue)
{
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=100" SOH "35=5" SOH "49=Buyer" SOH "56=Seller" SOH "34=100101" SOH "52=10:11:12.123" SOH
        "9999=.123" SOH "9998=123." SOH "9997=12.3.4" SOH "9996=12A.5" SOH "9995=-" SOH "10=097" SOH);

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    auto [processed, status] = decoder.parse(message);
    ASSERT_EQ(Result::Success, status);

    const auto fields = decoder.fields();
    std::vector<uint16_t> tags(fields.size());
    for (size_t i = 0; i < fields.size(); ++i)
    {
        tags[i] = fields[i].m_tag;
    }

    FieldDecoder field{message, fields, tags, static_cast<int32_t>(fields.size())};

    const auto leadingDot = field.getFixedDecimal<9999, false, RecordType::Message>();
    EXPECT_FALSE(leadingDot.has_value());
    EXPECT_EQ(Result::InvalidValue, leadingDot.error());

    const auto trailingDot = field.getFixedDecimal<9998, false, RecordType::Message>();
    EXPECT_FALSE(trailingDot.has_value());
    EXPECT_EQ(Result::InvalidValue, trailingDot.error());

    const auto multipleDots = field.getFixedDecimal<9997, false, RecordType::Message>();
    EXPECT_FALSE(multipleDots.has_value());
    EXPECT_EQ(Result::InvalidValue, multipleDots.error());

    const auto nonDigit = field.getFixedDecimal<9996, false, RecordType::Message>();
    EXPECT_FALSE(nonDigit.has_value());
    EXPECT_EQ(Result::InvalidValue, nonDigit.error());

    const auto signOnly = field.getFixedDecimal<9995, false, RecordType::Message>();
    EXPECT_FALSE(signOnly.has_value());
    EXPECT_EQ(Result::InvalidValue, signOnly.error());
}

TEST(FieldDecoder, GetUint32InvalidValue)
{
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=83" SOH "35=5" SOH "49=Buyer" SOH "56=Seller" SOH "34=100101" SOH "52=10:11:12.123" SOH
        "9999=ABC" SOH "9998=99999999999" SOH "9997=-" SOH "10=130" SOH);

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    auto [processed, status] = decoder.parse(message);
    ASSERT_EQ(Result::Success, status);

    const auto fields = decoder.fields();
    std::vector<uint16_t> tags(fields.size());
    for (size_t i = 0; i < fields.size(); ++i)
    {
        tags[i] = fields[i].m_tag;
    }

    FieldDecoder field{message, fields, tags, static_cast<int32_t>(fields.size())};

    const auto nonDigit = field.getUint32<9999, false, RecordType::Message>();
    EXPECT_FALSE(nonDigit.has_value());
    EXPECT_EQ(Result::InvalidValue, nonDigit.error());

    const auto overflow = field.getUint32<9998, false, RecordType::Message>();
    EXPECT_FALSE(overflow.has_value());
    EXPECT_EQ(Result::InvalidLength, overflow.error());

    const auto signOnly = field.getInt32<9997, false, RecordType::Message>();
    EXPECT_FALSE(signOnly.has_value());
    EXPECT_EQ(Result::InvalidValue, signOnly.error());
}

// 10 digits is within MaxUint32Digits (unlike GetUint32InvalidValue's 11-digit case above,
// which fails the length check before conversion is even attempted), but 9999999999 is
// still past UINT32_MAX (4294967295) - convertToUint32 must bounds-check the parsed value
// itself rather than let the truncating cast to uint32_t silently wrap it.
TEST(FieldDecoder, GetUint32TrueOverflow)
{
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=82" SOH "35=5" SOH "49=Buyer" SOH "56=Seller" SOH "34=100101" SOH "52=10:11:12.123" SOH
        "9999=9999999999" SOH "9998=4294967295" SOH "10=078" SOH);

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    auto [processed, status] = decoder.parse(message);
    ASSERT_EQ(Result::Success, status);

    const auto fields = decoder.fields();
    std::vector<uint16_t> tags(fields.size());
    for (size_t i = 0; i < fields.size(); ++i)
    {
        tags[i] = fields[i].m_tag;
    }

    FieldDecoder field{message, fields, tags, static_cast<int32_t>(fields.size())};

    const auto overflow = field.getUint32<9999, false, RecordType::Message>();
    EXPECT_FALSE(overflow.has_value());
    EXPECT_EQ(Result::InvalidValue, overflow.error());

    const auto atMax = field.getUint32<9998, false, RecordType::Message>();
    ASSERT_TRUE(atMax.has_value());
    EXPECT_EQ(4294967295u, *atMax);
}

// Isolates the bug found while writing GetUint32TrueOverflow's boundary case: below
// UINT32_MAX (no overflow involved at all), asciiToUint64's SWAR fast path silently
// parsed only the first 8 characters of a longer field and dropped the rest — e.g.
// "1234567890" came back as 12345678. parseUnsignedDigits' chunking exists to fix
// exactly this.
TEST(FieldDecoder, GetUint32NineAndTenDigitValuesRoundTrip)
{
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=81" SOH "35=5" SOH "49=Buyer" SOH "56=Seller" SOH "34=100101" SOH "52=10:11:12.123" SOH
        "9999=123456789" SOH "9998=1234567890" SOH "10=228" SOH);

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    auto [processed, status] = decoder.parse(message);
    ASSERT_EQ(Result::Success, status);

    const auto fields = decoder.fields();
    std::vector<uint16_t> tags(fields.size());
    for (size_t i = 0; i < fields.size(); ++i)
    {
        tags[i] = fields[i].m_tag;
    }

    FieldDecoder field{message, fields, tags, static_cast<int32_t>(fields.size())};

    const auto nineDigits = field.getUint32<9999, false, RecordType::Message>();
    ASSERT_TRUE(nineDigits.has_value());
    EXPECT_EQ(123456789u, *nineDigits);

    const auto tenDigits = field.getUint32<9998, false, RecordType::Message>();
    ASSERT_TRUE(tenDigits.has_value());
    EXPECT_EQ(1234567890u, *tenDigits);
}

// Same shape as GetUint32TrueOverflow, for the signed side: 10/11 digits are within
// MaxInt32Chars but the magnitude can still exceed INT32_MIN/INT32_MAX.
TEST(FieldDecoder, GetInt32TrueOverflow)
{
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=116" SOH "35=5" SOH "49=Buyer" SOH "56=Seller" SOH "34=100101" SOH "52=10:11:12.123" SOH
        "9999=2147483648" SOH "9998=-2147483649" SOH "9997=-2147483648" SOH "9996=2147483647" SOH "10=254" SOH);

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    auto [processed, status] = decoder.parse(message);
    ASSERT_EQ(Result::Success, status);

    const auto fields = decoder.fields();
    std::vector<uint16_t> tags(fields.size());
    for (size_t i = 0; i < fields.size(); ++i)
    {
        tags[i] = fields[i].m_tag;
    }

    FieldDecoder field{message, fields, tags, static_cast<int32_t>(fields.size())};

    const auto positiveOverflow = field.getInt32<9999, false, RecordType::Message>();
    EXPECT_FALSE(positiveOverflow.has_value());
    EXPECT_EQ(Result::InvalidValue, positiveOverflow.error());

    const auto negativeOverflow = field.getInt32<9998, false, RecordType::Message>();
    EXPECT_FALSE(negativeOverflow.has_value());
    EXPECT_EQ(Result::InvalidValue, negativeOverflow.error());

    const auto atMin = field.getInt32<9997, false, RecordType::Message>();
    ASSERT_TRUE(atMin.has_value());
    EXPECT_EQ(-2147483648, *atMin);

    const auto atMax = field.getInt32<9996, false, RecordType::Message>();
    ASSERT_TRUE(atMax.has_value());
    EXPECT_EQ(2147483647, *atMax);
}

TEST(FieldDecoder, LengthAt)
{
    const auto logout = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=76" SOH "35=5" SOH "49=Buyer" SOH "56=Seller" SOH "34=100101" SOH "52=10:11:12.123" SOH
        "9999=ABC" SOH "9998=ABCDEFGHIJK" SOH "10=198" SOH);

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    auto [processed, status] = decoder.parse(logout);
    ASSERT_EQ(Result::Success, status);

    const auto fields = decoder.fields();
    std::vector<uint16_t> tags(fields.size());
    for (size_t i = 0; i < fields.size(); ++i)
    {
        tags[i] = fields[i].m_tag;
    }

    FieldDecoder field{logout, fields, tags, static_cast<int32_t>(fields.size())};

    const auto shortIndex = field.findIndex<9999, RecordType::Message>();
    const auto longIndex = field.findIndex<9998, RecordType::Message>();
    ASSERT_GE(shortIndex, 0);
    ASSERT_GE(longIndex, 0);
    EXPECT_EQ(3u, field.lengthAt(static_cast<int8_t>(shortIndex)));
    EXPECT_EQ(11u, field.lengthAt(static_cast<int8_t>(longIndex)));
}

TEST(FieldDecoder, GetInt32MissingField)
{
    const auto logout = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=50" SOH "35=5" SOH "49=Buyer" SOH "56=Seller" SOH "34=100101" SOH "52=10:11:12.123" SOH
        "10=179" SOH);

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    auto [processed, status] = decoder.parse(logout);
    ASSERT_EQ(Result::Success, status);

    const auto fields = decoder.fields();
    std::vector<uint16_t> tags(fields.size());
    for (size_t i = 0; i < fields.size(); ++i)
    {
        tags[i] = fields[i].m_tag;
    }

    FieldDecoder field{logout, fields, tags, static_cast<int32_t>(fields.size())};

    const auto optional = field.getInt32<9999, false, RecordType::Message>();
    const auto required = field.getInt32<9999, true, RecordType::Message>();
    EXPECT_FALSE(optional.has_value());
    EXPECT_EQ(Result::RequiredFieldMissing, required.error());
}

// The straightforward parse that convertToFixedDecimal must agree with:
// [-]digits[.digits], where at least one digit is on each side of a point.
static std::optional<utils::FixedDecimal> referenceDecimal(const std::string& text)
{
    const bool negative = text.starts_with('-');
    const auto value = text.substr(negative ? 1 : 0);
    const auto point = value.find('.');
    const auto whole = value.substr(0, point);
    const auto fraction = point == std::string::npos ? std::string{} : value.substr(point + 1);
    const auto isNumber = [](const std::string& digits)
    {
        return !digits.empty() && std::ranges::all_of(digits, [](const char c) { return c >= '0' && c <= '9'; });
    };
    if (!isNumber(whole) || (point != std::string::npos && !isNumber(fraction)))
    {
        return std::nullopt;
    }
    const auto mantissa = std::stoll(whole + fraction);
    return utils::FixedDecimal{negative ? -mantissa : mantissa, -static_cast<int32_t>(fraction.size())};
}

// A decoder over "8=FIX...|44=<value>|10=..." in a buffer of exactly that size, so
// that ASan sees a read past it, with a point in the field in front of the value.
template <typename Check>
static void withValue(const std::string& value, Check check)
{
    const std::string before = "8=FIXT.1.1" SOH "9=5" SOH "6=1.5" SOH "44=";
    const std::string message = before + value + SOH "10=000" SOH;
    const std::vector<uint8_t> data(message.begin(), message.end());
    std::array fields{Field{static_cast<uint16_t>(before.size()), 44, static_cast<uint16_t>(value.size())}};
    std::array<uint16_t, 1> tags{44};
    check(FieldDecoder{data, fields, tags, 1});
}

TEST(FieldDecoder, FixedDecimalsOfEveryShape)
{
    // Every number of digits on each side of the point, across the limits of the fast path.
    for (size_t whole = 0; whole <= 10; ++whole)
    {
        for (size_t fraction = 0; fraction <= 10; ++fraction)
        {
            for (const std::string sign : {"", "-"})
            {
                const std::string digits = "9182736450" "9182736450";
                for (const auto& value : {sign + digits.substr(0, whole) + "." + digits.substr(whole, fraction),
                                          sign + digits.substr(0, whole)})
                {
                    if (value.empty() || value.size() > utils::MaxDecimalChars || whole + fraction > 18)
                    {
                        continue;
                    }
                    const auto expected = referenceDecimal(value);
                    withValue(value, [&](const FieldDecoder& decoder)
                    {
                        const auto actual = decoder.getFixedDecimal<44, true, RecordType::Message>();
                        ASSERT_EQ(expected.has_value(), actual.has_value()) << value;
                        if (expected)
                        {
                            EXPECT_EQ(expected->mantissa(), actual.value().mantissa()) << value;
                        }
                        else
                        {
                            EXPECT_EQ(Result::InvalidValue, actual.error()) << value;
                        }
                    });
                }
            }
        }
    }
}

TEST(FieldDecoder, NumbersWithAnyOtherByteAreInvalid)
{
    for (const std::string valid : {"7", "1234567", "12345678", "1234567890"})
    {
        for (size_t i = 0; i < valid.size(); ++i)
        {
            for (int byte = 0; byte < 256; ++byte)
            {
                auto value = valid;
                value[i] = static_cast<char>(byte);
                const bool isDigit = byte >= '0' && byte <= '9';
                withValue(value, [&](const FieldDecoder& decoder)
                {
                    const auto actual = decoder.getUint32<44, true, RecordType::Message>();
                    if (!isDigit)
                    {
                        ASSERT_FALSE(actual.has_value()) << value << " byte " << byte;
                        EXPECT_EQ(Result::InvalidValue, actual.error());
                    }
                    else if (std::stoull(value) <= std::numeric_limits<uint32_t>::max())
                    {
                        ASSERT_TRUE(actual.has_value()) << value;
                        EXPECT_EQ(std::stoull(value), actual.value());
                    }
                });
            }
        }
    }
    for (const std::string valid : {"1234.5678", "12345678.12345678", "123456789.5"})
    {
        for (size_t i = 0; i < valid.size(); ++i)
        {
            for (int byte = 0; byte < 256; ++byte)
            {
                auto value = valid;
                value[i] = static_cast<char>(byte);
                const auto expected = referenceDecimal(value);
                withValue(value, [&](const FieldDecoder& decoder)
                {
                    const auto actual = decoder.getFixedDecimal<44, true, RecordType::Message>();
                    ASSERT_EQ(expected.has_value(), actual.has_value()) << value << " byte " << byte;
                    if (expected)
                    {
                        EXPECT_EQ(expected->mantissa(), actual.value().mantissa()) << value;
                    }
                });
            }
        }
    }
}

TEST(TagIndex, FirstTokenOfEachTag)
{
    // 44 is there twice, 38 not at all, and 5001 and 65535 are beyond the lookup table.
    std::vector<uint16_t> tags{8, 9, 35, 44, 1, 65535, 44, 5001, 2047, 0, 5001, 10};
    TagIndex<44, 38, 5001, 2047, 65535, 10> index;
    EXPECT_EQ(-1, index.at<44>());
    index.build(tags, static_cast<int32_t>(tags.size()));
    EXPECT_EQ(3, index.at<44>());
    EXPECT_EQ(-1, index.at<38>());
    EXPECT_EQ(7, index.at<5001>());
    EXPECT_EQ(8, index.at<2047>());
    EXPECT_EQ(5, index.at<65535>());
    EXPECT_EQ(11, index.at<10>());

    TagIndex<44, 10> partial;
    partial.build(tags, 3);
    EXPECT_EQ(-1, partial.at<44>());
    EXPECT_EQ(-1, partial.at<10>());

    TagIndex<5001> userDefinedOnly;
    userDefinedOnly.build(tags, static_cast<int32_t>(tags.size()));
    EXPECT_EQ(7, userDefinedOnly.at<5001>());
}

TEST(TagIndex, LongestMessage)
{
    std::vector<uint16_t> tags(256, 7);
    tags.back() = 44;
    TagIndex<7, 44> index;
    index.build(tags, 256);
    EXPECT_EQ(0, index.at<7>());
    EXPECT_EQ(255, index.at<44>());
}

}
