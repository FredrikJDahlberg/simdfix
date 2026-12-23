//
// Created by Fredrik Dahlberg on 2026-06-10.
//

#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "org/limitless/simdfix/generated/messages/FixMessageDecoders.hpp"
#include "org/limitless/simdfix/detail/parser/FieldDecoder.hpp"
#include "org/limitless/simdfix/decoder/GroupDecoder.hpp"
#include "org/limitless/simdfix/utils/Conversions.hpp"

#include "org/limitless/simdfix/generated/messages/FixTypes.hpp"

namespace org::limitless::simdfix::decoder {

using namespace org::limitless::simdfix::generated::config;
using namespace org::limitless::simdfix::generated::messages;

#define SOH "\x01"

static constexpr auto Empty = std::string_view{};

// Group: NoHops(627)=2, repeats of HopSendingTime(629)/HopCompID(628)
TEST(GroupDecoder, ScopesFieldLookupToCurrentRepeat)
{
    const auto logout = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=84" SOH "35=5" SOH "49=Buyer" SOH "56=Seller" SOH "34=100101" SOH "52=10:11:12.123" SOH
        "627=2" SOH "629=10" SOH "628=12" SOH "629=37" SOH "628=20" SOH "10=211" SOH);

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
    GroupDecoder group{field};
    group.wrap<627>();
    ASSERT_EQ(2u, group.count());

    ASSERT_TRUE(group.hasNext());
    group.next();
    {
        const auto sendingTime = field.getUint32<629, false, RecordType::Group>().value_or(0);
        const auto compID = field.getString<628, false, RecordType::Group>().value_or(Empty);
        EXPECT_EQ(10u, sendingTime);
        EXPECT_EQ("12", compID);
    }

    ASSERT_TRUE(group.hasNext());
    group.next();
    {
        const auto sendingTime = field.getUint32<629, false, RecordType::Group>().value_or(0);
        const auto compID = field.getString<628, false, RecordType::Group>().value_or(Empty);
        EXPECT_EQ(37u, sendingTime);
        EXPECT_EQ("20", compID);
    }

    EXPECT_FALSE(group.hasNext());
    group.clear();

    // Outside any group scope, lookups search the whole message again.
    const auto firstSendingTime = field.getUint32<629, false, RecordType::Message>().value_or(0);
    EXPECT_EQ(10u, firstSendingTime);
}

// Re-wrapping after a full iteration (without calling clear()) leaves the
// final repeat's scope pushed but never popped. Repeating this more times
// than MaxGroupDepth would overflow the scope stack and corrupt m_scopeDepth.
TEST(GroupDecoder, RewrapWithoutClearDoesNotLeakScopeDepth)
{
    const auto logout = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=84" SOH "35=5" SOH "49=Buyer" SOH "56=Seller" SOH "34=100101" SOH "52=10:11:12.123" SOH
        "627=2" SOH "629=10" SOH "628=12" SOH "629=37" SOH "628=20" SOH "10=211" SOH);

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
    GroupDecoder group{field};

    // MaxGroupDepth is 8; iterate well beyond that without clear() to ensure
    // wrap() pops the leftover scope from the previous iteration.
    for (int i = 0; i < 16; ++i)
    {
        group.wrap<627>();
        ASSERT_EQ(2u, group.count());

        ASSERT_TRUE(group.hasNext());
        group.next();
        {
            const auto sendingTime = field.getUint32<629, false, RecordType::Group>().value_or(0);
            const auto compID = field.getString<628, false, RecordType::Group>().value_or(Empty);
            EXPECT_EQ(10u, sendingTime);
            EXPECT_EQ("12", compID);
        }

        ASSERT_TRUE(group.hasNext());
        group.next();
        {
            const auto sendingTime = field.getUint32<629, false, RecordType::Group>().value_or(0);
            const auto compID = field.getString<628, false, RecordType::Group>().value_or(Empty);
            EXPECT_EQ(37u, sendingTime);
            EXPECT_EQ("20", compID);
        }

        EXPECT_FALSE(group.hasNext());
    }
}

// A group whose NumInGroup tag is absent reads as empty rather than failing,
// and leaves no scope behind from a previous wrap.
TEST(GroupDecoder, AbsentGroupIsEmpty)
{
    const auto logout = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=84" SOH "35=5" SOH "49=Buyer" SOH "56=Seller" SOH "34=100101" SOH "52=10:11:12.123" SOH
        "627=2" SOH "629=10" SOH "628=12" SOH "629=37" SOH "628=20" SOH "10=211" SOH);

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
    GroupDecoder group{field};
    group.wrap<627>();
    ASSERT_TRUE(group.hasNext());
    group.next();
    const auto sendingTime = field.getUint32<629, false, RecordType::Group>().value_or(0);
    EXPECT_EQ(10u, sendingTime);

    group.wrap<9999>();
    EXPECT_EQ(0u, group.count());
    EXPECT_FALSE(group.hasNext());
    const auto scope = field.groupScope();
    EXPECT_EQ(0, scope.begin);
    EXPECT_EQ(static_cast<int32_t>(fields.size()), scope.end);
}

// A message as (tag, value) pairs, held in heap arrays of exactly its size, so that
// ASan sees any read past its last token.
struct TestMessage
{
    std::vector<uint8_t> data;
    std::vector<Field> fields;
    std::vector<uint16_t> tags;

    TestMessage(const std::initializer_list<std::pair<uint16_t, std::string_view>> values)
    {
        // Room in front of the first value, as the tag of a real message has.
        data.assign(32, ' ');
        fields.reserve(values.size());
        tags.reserve(values.size());
        for (const auto& [tag, value] : values)
        {
            fields.push_back({static_cast<uint16_t>(data.size()), tag, static_cast<uint16_t>(value.size())});
            tags.push_back(tag);
            data.insert(data.end(), value.begin(), value.end());
            data.push_back(FieldEnd);
        }
        data.insert(data.end(), 8, ' ');
    }

    [[nodiscard]] FieldDecoder decoder()
    {
        return FieldDecoder{data, fields, tags, static_cast<int32_t>(fields.size())};
    }
};

// NumInGroup is the sender's claim. Entries that are not there read as empty, and
// however many it claims, there are no more than the four fields after it could hold.
TEST(GroupDecoder, EntriesBeyondTheMessageAreEmpty)
{
    for (const auto& [claimed, empty] : {std::pair{"2", ""}, {"3", "??"}, {"4", "????"}, {"100", "????"},
                                          {"4294967295", "????"}})
    {
        TestMessage message{{35, "A"}, {627, claimed}, {628, "H1"}, {629, "11"}, {628, "H2"}, {629, "12"}};
        auto field = message.decoder();
        GroupDecoder group{field};
        group.wrap<627>();
        EXPECT_EQ(std::stoul(claimed), group.count());
        std::string seen;
        for (int i = 0; i < 1'000 && group.hasNext(); ++i)
        {
            group.next();
            seen += field.getString<628, false, RecordType::Group>().value_or("?");
            seen += field.getString<629, false, RecordType::Group>().value_or("?");
        }
        EXPECT_EQ(std::string{"H111H212"} + empty, seen) << "claimed " << claimed;
    }
}

TEST(GroupDecoder, CountAsTheLastFieldHasNoEntries)
{
    TestMessage message{{35, "A"}, {627, "2"}};
    auto field = message.decoder();
    GroupDecoder group{field};
    group.wrap<627>();
    EXPECT_EQ(2U, group.count());
    EXPECT_FALSE(group.hasNext());
}

// next() without asking hasNext() leaves an empty entry, not one outside the message.
TEST(GroupDecoder, NextPastTheLastEntryIsEmpty)
{
    TestMessage message{{35, "A"}, {627, "9"}, {628, "H1"}};
    auto field = message.decoder();
    GroupDecoder group{field};
    group.wrap<627>();
    group.next();
    for (int i = 0; i < 20; ++i)
    {
        group.next();
        const auto [begin, end] = field.groupScope();
        ASSERT_EQ(begin, end);
        ASSERT_LE(end, 3);
        EXPECT_FALSE((field.getString<628, false, RecordType::Group>().has_value()));
    }
}

// A nested group that claims too many entries does not run into the next outer entry.
TEST(GroupDecoder, NestedCountStaysInItsOuterEntry)
{
    TestMessage message{{35, "A"}, {100, "2"},
        {101, "A"}, {200, "5"}, {201, "a1"}, {201, "a2"},
        {101, "B"}, {200, "5"}, {201, "b1"}, {10, "000"}};
    auto field = message.decoder();
    GroupDecoder outer{field};
    GroupDecoder inner{field};
    std::string seen;
    outer.wrap<100>();
    while (outer.hasNext())
    {
        outer.next();
        seen += field.getString<101, false, RecordType::Group>(0).value_or("?");
        inner.wrap<200>(1);
        for (int i = 0; i < 100 && inner.hasNext(); ++i)
        {
            inner.next();
            seen += field.getString<201, false, RecordType::Group>(1).value_or("?");
        }
    }
    EXPECT_EQ("Aa1a2Bb1?", seen);
}

}
