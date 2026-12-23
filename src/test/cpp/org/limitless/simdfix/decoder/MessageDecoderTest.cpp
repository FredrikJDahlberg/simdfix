//
// Created by Fredrik Dahlberg on 2026-04-24.
//
#include <algorithm>
#include <array>
#include <chrono>
#include <ranges>
#include <span>
#include <string>
#include <vector>
#include <iostream>
#include <streambuf>

#include <gtest/gtest.h>

#include "org/limitless/simdfix/Types.hpp"
#include "org/limitless/simdfix/generated/messages/FixMessageDecoders.hpp"
#include "org/limitless/simdfix/generated/messages/FixMessageHandler.hpp"

#define SOH "\x01"

namespace org::limitless::simdfix::decoder {

using namespace org::limitless::simdfix::decoder;
using namespace org::limitless::simdfix::generated::config;
using namespace org::limitless::simdfix::generated::messages;

// Copies a message into an exact-size heap buffer so AddressSanitizer flags any
// read past the logical end. A string-literal span (makeSpan) leaves a readable
// '\0' immediately after the message, which would mask a one-byte tail over-read.
[[nodiscard]] inline std::vector<uint8_t> heap(const std::span<const uint8_t> source)
{
    return {source.begin(), source.end()};
}

TEST(MessageDecoder, Logon)
{
    const auto login = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=118" SOH "35=A" SOH "49=Buyer" SOH "56=SellerSide" SOH "34=1" SOH
        "52=20190605-11:51:27.84800" SOH "1128=9" SOH "98=0" SOH "108=30" SOH "141=Y" SOH "553=Username" SOH
        "554=Password" SOH "1137=9" SOH "10=218" SOH
        // next message
        "8=FIXT.1.1" SOH "9=118" SOH
    );
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        using FixMessageHandler::handle;

        bool found = false;

        Result handle(LogonDecoder& logon)
        {
            const auto sender = logon.sender().value();
            EXPECT_EQ(std::string("Buyer"), std::string(reinterpret_cast<const char*>(sender.data()), sender.size()));
            EXPECT_EQ(Encryption::None, logon.encryptMethod().value());
            found = true;
            return Result::Success;
        }
    } app;

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    auto [processed, status] = decoder.parse(login, app);
    ASSERT_EQ(Result::Success, status);
    ASSERT_EQ(login.size() - 17, processed);
    ASSERT_TRUE(app.found);
}

TEST(MessageDecoder, Logout)
{
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        using FixMessageHandler::handle;

        bool found = false;

        // skip logon

        Result handle(LogoutDecoder&)
        {
            found = true;
            return Result::Success;
        }
    } app;

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    {
        const auto logout = utils::makeSpan(
              "8=FIXT.1.1" SOH "9=84" SOH "35=5" SOH "49=Buyer" SOH "56=Seller" SOH "34=100101" SOH "52=10:11:12.123" SOH
              "627=2" SOH "629=10" SOH "628=12" SOH "629=37" SOH "628=20" SOH "10=211" SOH);
        auto [processed, status] = decoder.parse(logout, app);
        ASSERT_EQ(Result::Success, status);
        ASSERT_EQ(logout.size(), processed);
        ASSERT_TRUE(app.found);
    }
    {
        const auto reject = utils::makeSpan("8=FIXT.1.1" SOH "9=41" SOH "35=Z" SOH
            "49=Buyer" SOH "56=Seller" SOH "34=100101" SOH "45=666" SOH "10=030" SOH);
        auto [processed, status] = decoder.parse(reject, app);
        ASSERT_EQ(Result::InvalidMessageType, status);
        ASSERT_EQ(reject.size(), processed);
    }
}

TEST(MessageDecoder, MessageFragment)
{
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        using FixMessageHandler::handle;

        bool found = false;

        // skip logon

        Result handle(LogoutDecoder&)
        {
            found = true;
            return Result::Success;
        }
    } app;

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    {
        const auto logout1 = utils::makeSpan(
              "8=FIXT.1.1" SOH "9=84" SOH "35=5" SOH "49=Buyer" SOH "56=Seller" SOH );
        auto [processed, status] = decoder.parse(logout1, app);
        ASSERT_EQ(Result::MessageFragment, status);
        ASSERT_EQ(0UL, processed);
        ASSERT_FALSE(app.found);
    }
    {
        const auto logout = utils::makeSpan(
              "8=FIXT.1.1" SOH "9=84" SOH "35=5" SOH "49=Buyer" SOH "56=Seller" SOH
              "34=100101" SOH "52=10:11:12.123" SOH "627=2" SOH "629=10" SOH
              "628=12" SOH "629=37" SOH "628=20" SOH "10=211" SOH);
        for (size_t length = 0; length < logout.size(); ++length)
        {
            const auto fragment = std::span(logout.data(), length);
            const auto [processed, status] = decoder.parse(fragment, app);
            ASSERT_EQ(0UL, processed) << "length = " << length << ", processed = " << processed;
            ASSERT_EQ(Result::MessageFragment, status) << "status = " << name(status) << " p=" << processed << ", l=" << length;
        }
        auto [processed, status] = decoder.parse(logout, app);
        ASSERT_EQ(Result::Success, status);
        ASSERT_EQ(107UL, processed);
    }
}

TEST(MessageDecoder, HopGroup1)
{
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        using FixMessageHandler::handle;

        bool found = false;

        Result handle(LogoutDecoder& logout)
        {
            auto& group = logout.hops();
            const auto count = group.count();
            EXPECT_EQ(2UL, count);
            group.next();
            {
                const auto v = group.hopCompID().value_or(String{});
                EXPECT_EQ(std::string{"12"}, std::string(v.data(), v.size()));
            }
            EXPECT_EQ(0UL, group.hopRefID().value_or(0));
            EXPECT_TRUE(group.hasNext());
            group.next();
            EXPECT_EQ(0UL, group.hopRefID().value_or(0));
            {
                const auto v = group.hopCompID().value_or(std::string{});
                EXPECT_EQ(std::string{"20"}, std::string(v.data(), v.size()));
            }
            EXPECT_FALSE(group.hasNext());
            return Result::Success;
        }
    } app;
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    const auto logout = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=84" SOH "35=5" SOH "49=Buyer" SOH "56=Seller" SOH "34=100101" SOH "52=10:11:12.123" SOH
        "627=2" SOH "629=10" SOH "628=12" SOH "629=37" SOH "628=20" SOH "10=211" SOH);
    auto[processed, status] = decoder.parse(logout, app);
    ASSERT_EQ(logout.size(), processed);
    ASSERT_EQ(Result::Success, status);
}


template <typename Span>
std::string toString(Span span)
{
    return std::string(reinterpret_cast<const char*>(span.data()), span.size());
}

TEST(MessageDecoder, HopGroup2)
{
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        using FixMessageHandler::handle;

        bool found = false;

        Result handle(LogoutDecoder& logout)
        {
            auto& group = logout.hops();
            const auto count = group.count();
            EXPECT_EQ(2UL, count);
            group.next();
            std::string empty{};
            EXPECT_EQ(empty, group.hopCompID().value_or(empty));
            EXPECT_EQ(0UL, group.hopRefID().value_or(0));
            EXPECT_TRUE(group.hasNext());
            group.next();
            EXPECT_EQ("20", toString(group.hopCompID().value()));
            EXPECT_FALSE(group.hasNext());
            return Result::Success;
        }
    } app;
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    const auto logout = utils::makeSpan("8=FIXT.1.1" SOH "9=86" SOH "35=5" SOH "49=Buyer" SOH "56=Seller" SOH
        "52=20260609-12:13:14.000" SOH "34=100101" SOH "627=2" SOH "629=10" SOH "629=37" SOH "628=20" SOH  "10=090" SOH);
    auto[processed, status] = decoder.parse(logout, app);
    ASSERT_EQ(logout.size(), processed);
    ASSERT_EQ(Result::Success, status);
}

TEST(MessageDecoder, HopGroup3)
{
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        using FixMessageHandler::handle;

        bool found = false;

        Result handle(LogoutDecoder& logout)
        {
            auto& group = logout.hops();
            const auto count = group.count();//.value_or(0);
            EXPECT_EQ(2UL, count);
            group.next();
            std::string empty{};
            EXPECT_EQ(empty, group.hopCompID().value_or(empty));
            EXPECT_EQ(utils::dateTimeToEpochUTC(std::string_view("20260609-12:13:14.000")),
                      group.hopSendingTime().value_or(std::chrono::milliseconds{0}));
            EXPECT_TRUE(group.hasNext());
            group.next();
            EXPECT_EQ(utils::dateTimeToEpochUTC(std::string_view("20260609-12:13:15.000")),
                      group.hopSendingTime().value_or(std::chrono::milliseconds{0}));
            EXPECT_EQ(empty, group.hopCompID().value_or(empty));
            EXPECT_FALSE(group.hasNext());
            return Result::Success;
        }
    } app;
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    const auto logout = utils::makeSpan("8=FIXT.1.1" SOH "9=108" SOH "35=5" SOH "49=Buyer" SOH "56=Seller" SOH
        "52=12:13:14.000" SOH "34=100101" SOH "627=2" SOH "629=20260609-12:13:14.000" SOH
        "629=20260609-12:13:15.000" SOH "10=253" SOH);
    auto[processed, status] = decoder.parse(logout, app);
    ASSERT_EQ(logout.size(), processed);
    ASSERT_EQ(Result::Success, status);
}

TEST(MessageDecoder, InvalidGroupCount)
{
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        using FixMessageHandler::handle;

        bool found = false;

        Result handle(LogoutDecoder& logout)
        {
            auto& group = logout.hops();
            const auto count = group.count();
            EXPECT_EQ(2UL, count);
            group.next();
            EXPECT_EQ("20", toString(group.hopCompID().value()));
            //EXPECT_EQ(10, group.hopRefID().value_or(0));
            EXPECT_TRUE(group.hasNext());
            group.next();
            EXPECT_FALSE(group.hasNext());
            return Result::Success;
        }
    } app;
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    const auto logout = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=70" SOH "35=5" SOH "49=Buyer" SOH "56=Seller" SOH "34=100101" SOH "52=12:12:12.123" SOH
        "627=2" SOH "629=10" SOH "628=20" SOH "10=071" SOH);
    auto[processed, status] = decoder.parse(logout, app);
    ASSERT_EQ(logout.size(), processed);
    ASSERT_EQ(Result::Success, status);
}

TEST(MessageDecoder, NewOrderSingle)
{
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        using FixMessageHandler::handle;

        bool found = false;

        Result handle(NewOrderSingleDecoder& order)
        {
            EXPECT_EQ("ORDER1", toString(order.clOrdID().value()));
            EXPECT_EQ(HandlInst::AutoPrivate, order.handlInst().value());
            EXPECT_EQ("AAPL", toString(order.symbol().value()));
            EXPECT_EQ(Side::Buy, order.side().value());
            EXPECT_EQ(100U, order.orderQty().value());
            EXPECT_EQ(OrdType::Limit, order.ordType().value());
            EXPECT_EQ(utils::FixedDecimal(15000, 0), order.price().value());
            found = true;
            return Result::Success;
        }
    } app;

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=0129" SOH "35=D" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=1" SOH "52=20260613-19:26:13.959" SOH
        "11=ORDER1" SOH "21=1" SOH "55=AAPL" SOH "54=1" SOH "60=20260613-19:26:13.959" SOH
        "38=100" SOH "40=2" SOH "44=15000" SOH "10=126" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::Success, status);
    ASSERT_TRUE(app.found);
}

TEST(MessageDecoder, NewOrderSingleWithDateAndTime)
{
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        using FixMessageHandler::handle;

        bool found = false;

        Result handle(NewOrderSingleDecoder& order)
        {
            EXPECT_EQ("ORDER2", toString(order.clOrdID().value()));
            EXPECT_EQ("AAPL", toString(order.symbol().value()));
            EXPECT_EQ(Side::Buy, order.side().value());
            EXPECT_EQ(100U, order.orderQty().value());
            EXPECT_EQ(OrdType::Limit, order.ordType().value());

            const auto tradeDate = order.tradeDate();
            EXPECT_TRUE(tradeDate.has_value());
            EXPECT_EQ(std::chrono::milliseconds{1'781'308'800'000}, tradeDate.value());

            const auto maturityTime = order.maturityTime();
            EXPECT_TRUE(maturityTime.has_value());
            EXPECT_EQ(std::chrono::milliseconds{45'296'789}, maturityTime.value());

            found = true;
            return Result::Success;
        }
    } app;

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=0166" SOH "35=D" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=1" SOH "52=20260613-19:26:13.959" SOH
        "11=ORDER2" SOH "21=1" SOH "55=AAPL" SOH "54=1" SOH "60=20260613-19:26:13.959" SOH
        "38=100" SOH "40=2" SOH "44=120.00000000" SOH
        "75=20260613" SOH "1079=12:34:56.789" SOH "10=151" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::Success, status);
    ASSERT_TRUE(app.found);
}

TEST(MessageDecoder, LogonWithXmlData)
{
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        using FixMessageHandler::handle;

        bool found = false;

        Result handle(LogonDecoder& logon)
        {
            EXPECT_EQ(Encryption::None, logon.encryptMethod().value());
            EXPECT_EQ(30U, logon.heartbeatInterval().value());
            const auto data = logon.xmlData().get();
            EXPECT_TRUE(data.has_value());
            EXPECT_EQ(11U, data.value().size());
            EXPECT_EQ(std::string_view("<root/>test"),
                      std::string_view(reinterpret_cast<const char*>(data.value().data()), data.value().size()));
            found = true;
            return Result::Success;
        }
    } app;

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    const auto message = heap(utils::makeSpan(
        "8=FIXT.1.1" SOH "9=0090" SOH "35=A" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=1" SOH "52=20260613-19:26:13.959" SOH "98=0" SOH "108=30" SOH
        "212=11" SOH "213=<root/>test" SOH "10=124" SOH));
    auto [processed, status] = decoder.parse(Buffer{message.data(), message.size()}, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::Success, status);
    ASSERT_TRUE(app.found);
}

TEST(MessageDecoder, LogonWithXmlDataEmbeddedSoh)
{
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        using FixMessageHandler::handle;

        bool found = false;

        Result handle(LogonDecoder& logon)
        {
            EXPECT_EQ(Encryption::None, logon.encryptMethod().value());
            EXPECT_EQ(30U, logon.heartbeatInterval().value());
            const auto data = logon.xmlData().get();
            EXPECT_TRUE(data.has_value());
            EXPECT_EQ(12U, data.value().size());
            const std::array<uint8_t, 12> expected =
            {
                '<', 'r', 'o', 'o', 't', 0x01, '/', '>', 't', 'e', 's', 't'
            };
            EXPECT_TRUE(std::ranges::equal(data.value(), expected));
            found = true;
            return Result::Success;
        }
    } app;

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    const auto message = heap(utils::makeSpan(
        "8=FIXT.1.1" SOH "9=0091" SOH "35=A" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=1" SOH "52=20260613-19:26:13.959" SOH "98=0" SOH "108=30" SOH
        "212=12" SOH "213=<root" SOH "/>test" SOH "10=127" SOH));
    auto [processed, status] = decoder.parse(Buffer{message.data(), message.size()}, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::Success, status);
    ASSERT_TRUE(app.found);
}

TEST(MessageDecoder, LogonWithXmlDataInlineSkip)
{
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        using FixMessageHandler::handle;

        bool found = false;

        Result handle(LogonDecoder& logon)
        {
            EXPECT_EQ(Encryption::None, logon.encryptMethod().value());
            EXPECT_EQ(30U, logon.heartbeatInterval().value());
            const auto data = logon.xmlData().get();
            EXPECT_TRUE(data.has_value());
            EXPECT_EQ(12U, data.value().size());
            const std::array<uint8_t, 12> expected =
            {
                '<', 'r', 'o', 'o', 't', 0x01, '/', '>', 't', 'e', 's', 't'
            };
            EXPECT_TRUE(std::ranges::equal(data.value(), expected));
            found = true;
            return Result::Success;
        }
    } app;

    // No DataFields argument: the default, generated from the spec, maps 212 to 213.
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    const auto message = heap(utils::makeSpan(
        "8=FIXT.1.1" SOH "9=0091" SOH "35=A" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=1" SOH "52=20260613-19:26:13.959" SOH "98=0" SOH "108=30" SOH
        "212=12" SOH "213=<root" SOH "/>test" SOH "10=127" SOH));
    auto [processed, status] = decoder.parse(Buffer{message.data(), message.size()}, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::Success, status);
    ASSERT_TRUE(app.found);
    const auto fields = decoder.fields();
    for (size_t i = 0; i < fields.size(); ++i)
    {
        if (fields[i].m_tag == 213)
        {
            EXPECT_EQ(12U, fields[i].m_length);
            break;
        }
    }
}

TEST(MessageDecoder, HeartbeatWithLongCompIds)
{
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        using FixMessageHandler::handle;

        bool found = false;

        Result handle(HeartbeatDecoder& heartbeat)
        {
            EXPECT_EQ("WRONGSENDER", toString(heartbeat.sender().value()));
            EXPECT_EQ("SEQUENCER", toString(heartbeat.target().value()));
            EXPECT_EQ(2U, heartbeat.sequenceNumber().value());
            found = true;
            return Result::Success;
        }
    } app;

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=59" SOH "35=0" SOH "49=WRONGSENDER" SOH
        "56=SEQUENCER" SOH "34=2" SOH "52=20260101-00:00:00" SOH "10=064" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::Success, status);
    ASSERT_TRUE(app.found);
}

TEST(MessageDecoder, ResendRequest)
{
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        using FixMessageHandler::handle;

        bool found = false;

        Result handle(ResendRequestDecoder& resend)
        {
            EXPECT_EQ(1U, resend.beginSeqNo().value());
            EXPECT_EQ(4U, resend.endSeqNo().value());
            EXPECT_EQ(5U, resend.sequenceNumber().value());
            found = true;
            return Result::Success;
        }
    } app;

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=0064" SOH "35=2" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=5" SOH "52=20260613-19:26:13.959" SOH "7=1" SOH "16=4" SOH "10=162" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::Success, status);
    ASSERT_TRUE(app.found);
}

TEST(MessageDecoder, Reject)
{
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        using FixMessageHandler::handle;

        bool found = false;

        Result handle(RejectDecoder& reject)
        {
            EXPECT_EQ(9U, reject.refSeqNum().value());
            EXPECT_EQ(55U, reject.refTagID().value());
            EXPECT_EQ(MessageType::NewOrderSingle, reject.refMsgType().value());
            EXPECT_EQ(SessionRejectReason::RequiredTagMissing, reject.sessionRejectReason().value());
            EXPECT_EQ("Missing Symbol", toString(reject.text().value()));
            found = true;
            return Result::Success;
        }
    } app;

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=0098" SOH "35=3" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=10" SOH "52=20260613-19:26:13.959" SOH "45=9" SOH "371=55" SOH "372=D" SOH
        "373=1" SOH "58=Missing Symbol" SOH "10=191" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::Success, status);
    ASSERT_TRUE(app.found);
}

TEST(MessageDecoder, RejectMinimal)
{
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        using FixMessageHandler::handle;

        bool found = false;

        Result handle(RejectDecoder& reject)
        {
            EXPECT_EQ(2U, reject.refSeqNum().value());
            EXPECT_FALSE(reject.refTagID().has_value());
            EXPECT_FALSE(reject.refMsgType().has_value());
            EXPECT_FALSE(reject.sessionRejectReason().has_value());
            EXPECT_FALSE(reject.text().has_value());
            found = true;
            return Result::Success;
        }
    } app;

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=0060" SOH "35=3" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=3" SOH "52=20260613-19:26:13.959" SOH "45=2" SOH "10=247" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::Success, status);
    ASSERT_TRUE(app.found);
}

TEST(MessageDecoder, SequenceReset)
{
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        using FixMessageHandler::handle;

        bool found = false;

        Result handle(SequenceResetDecoder& seqReset)
        {
            EXPECT_EQ(GapFillFlag::GapFillMessage, seqReset.gapFillFlag().value());
            EXPECT_EQ(10U, seqReset.newSeqNo().value());
            found = true;
            return Result::Success;
        }
    } app;

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=0067" SOH "35=4" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=5" SOH "52=20260613-19:26:13.959" SOH "123=Y" SOH "36=10" SOH "10=093" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::Success, status);
    ASSERT_TRUE(app.found);
}

TEST(MessageDecoder, SequenceResetNoGapFill)
{
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        using FixMessageHandler::handle;

        bool found = false;

        Result handle(SequenceResetDecoder& seqReset)
        {
            EXPECT_FALSE(seqReset.gapFillFlag().has_value());
            EXPECT_EQ(10U, seqReset.newSeqNo().value());
            found = true;
            return Result::Success;
        }
    } app;

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=0061" SOH "35=4" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=5" SOH "52=20260613-19:26:13.959" SOH "36=10" SOH "10=042" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::Success, status);
    ASSERT_TRUE(app.found);
}

TEST(MessageDecoder, ExecutionReportFill)
{
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        using FixMessageHandler::handle;

        bool found = false;

        Result handle(ExecutionReportDecoder& report)
        {
            EXPECT_EQ("ORD001", toString(report.orderID().value()));
            EXPECT_EQ("CL001", toString(report.clOrdID().value()));
            EXPECT_EQ("EXEC001", toString(report.execID().value()));
            EXPECT_EQ(ExecType::Trade, report.execType().value());
            EXPECT_EQ(OrdStatus::Filled, report.ordStatus().value());
            EXPECT_EQ("AAPL", toString(report.symbol().value()));
            EXPECT_EQ(Side::Buy, report.side().value());
            EXPECT_EQ(100U, report.orderQty().value());
            EXPECT_EQ(utils::FixedDecimal(15050, -2), report.price().value());
            EXPECT_EQ(100U, report.lastQty().value());
            EXPECT_EQ(utils::FixedDecimal(15050, -2), report.lastPx().value());
            EXPECT_EQ(0U, report.leavesQty().value());
            EXPECT_EQ(100U, report.cumQty().value());
            EXPECT_EQ(utils::FixedDecimal(15050, -2), report.avgPx().value());
            found = true;
            return Result::Success;
        }
    } app;

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=0208" SOH "35=8" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=3" SOH "52=20260613-19:26:13.959" SOH
        "37=ORD001" SOH "11=CL001" SOH "17=EXEC001" SOH "150=F" SOH "39=2" SOH
        "55=AAPL" SOH "54=1" SOH "38=100" SOH "44=150.50000000" SOH
        "32=100" SOH "31=150.50000000" SOH "151=0" SOH "14=100" SOH
        "6=150.50000000" SOH "60=20260613-19:26:13.959" SOH "10=023" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::Success, status);
    ASSERT_TRUE(app.found);
}

TEST(MessageDecoder, ExecutionReportMinimal)
{
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        using FixMessageHandler::handle;

        bool found = false;

        Result handle(ExecutionReportDecoder& report)
        {
            EXPECT_EQ("ORD002", toString(report.orderID().value()));
            EXPECT_FALSE(report.clOrdID().has_value());
            EXPECT_EQ("EXEC002", toString(report.execID().value()));
            EXPECT_EQ(ExecType::New, report.execType().value());
            EXPECT_EQ(OrdStatus::New, report.ordStatus().value());
            EXPECT_EQ("MSFT", toString(report.symbol().value()));
            EXPECT_EQ(Side::Sell, report.side().value());
            EXPECT_FALSE(report.orderQty().has_value());
            EXPECT_FALSE(report.price().has_value());
            EXPECT_FALSE(report.lastQty().has_value());
            EXPECT_FALSE(report.lastPx().has_value());
            EXPECT_EQ(200U, report.leavesQty().value());
            EXPECT_EQ(0U, report.cumQty().value());
            EXPECT_FALSE(report.text().has_value());
            found = true;
            return Result::Success;
        }
    } app;

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=0142" SOH "35=8" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=1" SOH "52=20260613-19:26:13.959" SOH
        "37=ORD002" SOH "17=EXEC002" SOH "150=0" SOH "39=0" SOH
        "55=MSFT" SOH "54=2" SOH "151=200" SOH "14=0" SOH
        "6=0" SOH "60=20260613-19:26:13.959" SOH "10=249" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(Result::Success, status);
    ASSERT_EQ(message.size(), processed);
    ASSERT_TRUE(app.found);
}

// Frames a FIXT.1.1 message around body: prepends BeginString and BodyLength,
// appends the CheckSum.
[[nodiscard]] std::vector<uint8_t> frame(const std::string& body)
{
    std::string message = "8=FIXT.1.1" SOH "9=" + std::to_string(body.size()) + SOH + body;
    uint32_t sum = 0;
    for (const auto byte : message)
    {
        sum += static_cast<uint8_t>(byte);
    }
    const auto checkSum = std::to_string(sum & 0xff);
    message += "10=" + std::string(3 - checkSum.size(), '0') + checkSum + SOH;
    return {message.begin(), message.end()};
}

// Group1(1000) entries each carry their own NestedGroup(2000). Every nested
// group must be read from its own outer entry, the outer entry's fields must
// still resolve while and after its nested group is iterated, and once
// iteration ends the message-level fields must resolve against the whole
// message again.
TEST(MessageDecoder, NestedGroups)
{
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        using FixMessageHandler::handle;

        bool found = false;
        std::vector<std::string> read;

        Result handle(ExecutionReportDecoder& report)
        {
            for (int pass = 0; pass < 2; ++pass)
            {
                auto& outer = report.group1();
                EXPECT_EQ(2U, outer.count());
                while (outer.hasNext())
                {
                    outer.next();
                    const auto compID = toString(outer.group1CompID().value_or(std::string_view{}));
                    read.push_back(compID + ":" + std::to_string(outer.group1RefID().value_or(0)));
                    auto& inner = outer.nestedGroup();
                    read.push_back(compID + ".count=" + std::to_string(inner.count()));
                    while (inner.hasNext())
                    {
                        inner.next();
                        const auto name = toString(inner.name().value_or(std::string_view{}));
                        // An outer field between two inner ones, in the same inner entry.
                        const auto outerRefID = outer.group1RefID().value_or(0);
                        read.push_back(name + ":" + std::to_string(inner.nestedOne().value_or(0)) +
                                       " in " + std::to_string(outerRefID));
                    }
                    read.push_back(compID + " after:" + std::to_string(outer.group1RefID().value_or(0)));
                }
                EXPECT_EQ("MSFT", toString(report.symbol().value_or(std::string_view{})));
                EXPECT_EQ(200U, report.leavesQty().value_or(0));
            }
            found = true;
            return Result::Success;
        }
    } app;

    const auto message = frame(
        "35=8" SOH "49=SENDER" SOH "56=TARGET" SOH "34=1" SOH "52=20260613-19:26:13.959" SOH
        "37=ORD002" SOH "17=EXEC002" SOH "150=0" SOH "39=0" SOH "55=MSFT" SOH "54=2" SOH
        "151=200" SOH "14=0" SOH "6=0" SOH "60=20260613-19:26:13.959" SOH
        "1000=2" SOH
            "1001=A" SOH "1003=1" SOH
            "2000=2" SOH
                "2001=A1" SOH "601=11" SOH
                "2001=A2" SOH "601=12" SOH
            "1001=B" SOH "1003=2" SOH
            "2000=1" SOH
                "2001=B1" SOH "601=21" SOH);

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    auto [processed, status] = decoder.parse(Buffer{message.data(), message.size()}, app);
    ASSERT_EQ(Result::Success, status);
    ASSERT_EQ(message.size(), processed);
    ASSERT_TRUE(app.found);

    const std::vector<std::string> onePass{
        "A:1", "A.count=2", "A1:11 in 1", "A2:12 in 1", "A after:1",
        "B:2", "B.count=1", "B1:21 in 2", "B after:2"};
    std::vector<std::string> expected{onePass};
    expected.insert(expected.end(), onePass.begin(), onePass.end());
    EXPECT_EQ(expected, app.read);
}

TEST(MessageDecoder, ExecutionReportReject)
{
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        using FixMessageHandler::handle;

        bool found = false;

        Result handle(ExecutionReportDecoder& report)
        {
            EXPECT_EQ("NONE", toString(report.orderID().value()));
            EXPECT_EQ("CL003", toString(report.clOrdID().value()));
            EXPECT_EQ("EXEC003", toString(report.execID().value()));
            EXPECT_EQ(ExecType::Rejected, report.execType().value());
            EXPECT_EQ(OrdStatus::Rejected, report.ordStatus().value());
            EXPECT_EQ("TSLA", toString(report.symbol().value()));
            EXPECT_EQ(Side::Buy, report.side().value());
            EXPECT_EQ(0U, report.leavesQty().value());
            EXPECT_EQ(0U, report.cumQty().value());
            EXPECT_EQ("Insufficient buying power", toString(report.text().value()));
            found = true;
            return Result::Success;
        }
    } app;

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=0176" SOH "35=8" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=5" SOH "52=20260613-19:26:13.959" SOH
        "37=NONE" SOH "11=CL003" SOH "17=EXEC003" SOH "150=8" SOH "39=8" SOH
        "55=TSLA" SOH "54=1" SOH "151=0" SOH "14=0" SOH
        "6=0" SOH "60=20260613-19:26:13.959" SOH
        "58=Insufficient buying power" SOH "10=180" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(Result::Success, status);
    ASSERT_EQ(message.size(), processed);
    ASSERT_TRUE(app.found);
}

TEST(MessageDecoder, InvalidBeginString)
{
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    struct AppHandler : FixMessageHandler<AppHandler>{} app;
    // "FIX.4.2" does not match the PayloadDecoder<Protocol::FIXT_1_1> expected prefix
    const auto message = utils::makeSpan(
        "8=FIX.4.2" SOH "9=0053" SOH "35=A" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=1" SOH "52=20260613-19:26:13.959" SOH "10=000" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(Result::InvalidBeginString, status) << name(status);
    ASSERT_EQ(0UL, processed);
}

TEST(MessageDecoder, InvalidCheckSum)
{
    // Use a valid Logon from the encoder test, but replace the checksum value
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    struct AppHandler : FixMessageHandler<AppHandler>{} app;
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=0067" SOH "35=A" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=1" SOH "52=20260613-19:26:13.959" SOH "98=0" SOH "108=30" SOH "10=999" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::InvalidCheckSum, status) << name(status);
}

TEST(MessageDecoder, InvalidMessageType)
{
    // Valid structure but MsgType 'Z' is not registered in the handler
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    struct AppHandler : FixMessageHandler<AppHandler>{} app;
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=0067" SOH "35=Z" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=1" SOH "52=20260613-19:26:13.959" SOH "98=0" SOH "108=30" SOH "10=099" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::InvalidMessageType, status) << name(status);
}

TEST(MessageDecoder, InvalidSenderCompId)
{
    // Valid Logon but SenderCompID "WRONG!" does not match the session context
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    SessionContext context{"FIXT.1.1", "SENDER", "TARGET"};

    struct AppHandler : FixMessageHandler<AppHandler>{} app;
    app.setSessionContext(context);
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=0067" SOH "35=A" SOH "49=WRONG!" SOH "56=TARGET" SOH
        "34=1" SOH "52=20260613-19:26:13.959" SOH "98=0" SOH "108=30" SOH "10=055" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::InvalidSenderCompId, status) << name(status);
    EXPECT_EQ(49u, app.lastFailedTag());
}

TEST(MessageDecoder, InvalidTargetCompId)
{
    // Valid Logon but TargetCompID "WRONG!" does not match the session context
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    SessionContext context{"FIXT.1.1", "SENDER", "TARGET"};

    struct AppHandler : FixMessageHandler<AppHandler>{} app;
    app.setSessionContext(context);
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=0067" SOH "35=A" SOH "49=SENDER" SOH "56=WRONG!" SOH
        "34=1" SOH "52=20260613-19:26:13.959" SOH "98=0" SOH "108=30" SOH "10=049" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::InvalidTargetCompId, status) << name(status);
    EXPECT_EQ(56u, app.lastFailedTag());
}

TEST(MessageDecoder, InvalidBeginStringSessionMismatch)
{
    // Wire BeginString is well-formed FIXT.1.1 and passes PayloadDecoder's own
    // tokenizer-level check (see MessageDecoder.InvalidBeginString, a different
    // code path) — but the session context expects a different protocol, so
    // validateSession()'s own BeginString check is what fails here. Reuses the
    // exact bytes of the valid Logon in MessageDecoder.Logon, so the checksum is
    // already proven correct; only the injected SessionContext differs.
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    SessionContext context{"WRONG.PROTO", "Buyer", "SellerSide"};

    struct AppHandler : FixMessageHandler<AppHandler>{} app;
    app.setSessionContext(context);
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=118" SOH "35=A" SOH "49=Buyer" SOH "56=SellerSide" SOH "34=1" SOH
        "52=20190605-11:51:27.84800" SOH "1128=9" SOH "98=0" SOH "108=30" SOH "141=Y" SOH "553=Username" SOH
        "554=Password" SOH "1137=9" SOH "10=218" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::InvalidBeginString, status) << name(status);
    EXPECT_EQ(8u, app.lastFailedTag());
}

TEST(MessageDecoder, MissingSendingTime)
{
    // Valid structure but missing tag 52 (SendingTime)
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    struct AppHandler : FixMessageHandler<AppHandler>{} app;
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=0042" SOH "35=A" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=1" SOH "98=0" SOH "108=30" SOH "10=094" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::InvalidSendingTime, status) << name(status);
    EXPECT_EQ(52u, app.lastFailedTag());
}

TEST(MessageDecoder, MissingSequenceNumber)
{
    // Valid structure but missing tag 34 (MsgSeqNum)
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    struct AppHandler : FixMessageHandler<AppHandler>{} app;
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=0062" SOH "35=A" SOH "49=SENDER" SOH "56=TARGET" SOH
        "52=20260613-19:26:13.959" SOH "98=0" SOH "108=30" SOH "10=111" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::InvalidSequenceNumber, status) << name(status);
    EXPECT_EQ(34u, app.lastFailedTag());
}

TEST(MessageDecoder, MissingRequiredField)
{
    // Logon without HeartbeatInterval (tag 108) — required by the protocol
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    struct AppHandler : FixMessageHandler<AppHandler>{} app;
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=0060" SOH "35=A" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=1" SOH "52=20260613-19:26:13.959" SOH "98=0" SOH "10=009" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::RequiredFieldMissing, status) << name(status);
    EXPECT_EQ(108u, app.lastFailedTag());
}

TEST(MessageDecoder, LastFailedTagResetsOnTheNextMessage)
{
    // A validate() failure's tag must not leak into a later, unrelated message on
    // the same long-lived handler — FixMessageHandler::handle(TokenizedMessage&)
    // resets it before every dispatch, not just on the next failure.
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    struct AppHandler : FixMessageHandler<AppHandler>{} app;
    {
        // Same missing-HeartbeatInterval Logon as MissingRequiredField.
        const auto message = utils::makeSpan(
            "8=FIXT.1.1" SOH "9=0060" SOH "35=A" SOH "49=SENDER" SOH "56=TARGET" SOH
            "34=1" SOH "52=20260613-19:26:13.959" SOH "98=0" SOH "10=009" SOH);
        auto [processed, status] = decoder.parse(message, app);
        ASSERT_EQ(message.size(), processed);
        ASSERT_EQ(Result::RequiredFieldMissing, status) << name(status);
        ASSERT_EQ(108u, app.lastFailedTag());
    }
    {
        // Same valid Logon as MessageDecoder.Logon, on the same handler instance.
        const auto message = utils::makeSpan(
            "8=FIXT.1.1" SOH "9=118" SOH "35=A" SOH "49=Buyer" SOH "56=SellerSide" SOH "34=1" SOH
            "52=20190605-11:51:27.84800" SOH "1128=9" SOH "98=0" SOH "108=30" SOH "141=Y" SOH "553=Username" SOH
            "554=Password" SOH "1137=9" SOH "10=218" SOH);
        auto [processed, status] = decoder.parse(message, app);
        ASSERT_EQ(message.size(), processed);
        ASSERT_EQ(Result::Success, status) << name(status);
        EXPECT_EQ(0u, app.lastFailedTag()) << "a later success must clear the earlier failure's tag";
    }
}

TEST(MessageDecoder, TokenizedMessageReadsTagsBeforeDispatch)
{
    // The window TokenizedMessage's tag accessors exist for: a handler intercepting
    // handle(TokenizedMessage&) knows only the MsgType, and still needs MsgSeqNum for
    // a message whose validate() fails and whose typed handler therefore never runs.
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        uint32_t seqNum = 0;
        bool gapFill = false;
        bool sawText = false;

        Result handle(const TokenizedMessage& message)
        {
            seqNum = message.getUint32<34>().value_or(0u);
            const auto flag = message.getString<123>();
            gapFill = flag && *flag == "Y";
            sawText = message.getString<58>().has_value();
            return FixMessageHandler::handle(message);
        }
    } app;

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    {
        // The SequenceResetGapFill message: 34 and 123 both present, 58 absent.
        const auto message = utils::makeSpan(
            "8=FIXT.1.1" SOH "9=0067" SOH "35=4" SOH "49=SENDER" SOH "56=TARGET" SOH
            "34=5" SOH "52=20260613-19:26:13.959" SOH "123=Y" SOH "36=10" SOH "10=093" SOH);
        auto [processed, status] = decoder.parse(message, app);
        ASSERT_EQ(message.size(), processed);
        ASSERT_EQ(Result::Success, status) << name(status);
        EXPECT_EQ(5u, app.seqNum);
        EXPECT_TRUE(app.gapFill);
        EXPECT_FALSE(app.sawText) << "an absent tag must not read as present";
    }
    {
        // The MissingRequiredField Logon: no typed handler runs, but the read landed.
        const auto message = utils::makeSpan(
            "8=FIXT.1.1" SOH "9=0060" SOH "35=A" SOH "49=SENDER" SOH "56=TARGET" SOH
            "34=1" SOH "52=20260613-19:26:13.959" SOH "98=0" SOH "10=009" SOH);
        auto [processed, status] = decoder.parse(message, app);
        ASSERT_EQ(message.size(), processed);
        ASSERT_EQ(Result::RequiredFieldMissing, status) << name(status);
        EXPECT_EQ(1u, app.seqNum);
        EXPECT_FALSE(app.gapFill);
    }
}

TEST(MessageDecoder, RequiredFieldOverLength)
{
    // NewOrderSingle with a 21-byte ClOrdID(11) — one past test.xml's declared
    // length="20" — present, so it clears the required-field check, but
    // validate() must still reject the overlength value rather than truncate it.
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    struct AppHandler : FixMessageHandler<AppHandler>{} app;
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=135" SOH "35=D" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=1" SOH "52=20260613-19:26:13.959" SOH
        "11=AAAAAAAAAAAAAAAAAAAAA" SOH "21=1" SOH "55=AAPL" SOH "54=1" SOH
        "60=20260613-19:26:13.959" SOH "38=100" SOH "40=2" SOH "10=087" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::InvalidLength, status) << name(status);
    EXPECT_EQ(11u, app.lastFailedTag());
}

TEST(MessageDecoder, OptionalFieldOverLength)
{
    // Same check, but on an optional field: NewOrderSingle's Text(58) is absent
    // in the passing case, so this exercises the other branch of validate()'s
    // length guard — only checked when the field is present at all.
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    struct AppHandler : FixMessageHandler<AppHandler>{} app;
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=189" SOH "35=D" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=1" SOH "52=20260613-19:26:13.959" SOH
        "11=ORDER1" SOH "21=1" SOH "55=AAPL" SOH "54=1" SOH "60=20260613-19:26:13.959" SOH
        "38=100" SOH "40=2" SOH
        "58=BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB" SOH "10=037" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::InvalidLength, status) << name(status);
    EXPECT_EQ(58u, app.lastFailedTag());
}

TEST(MessageDecoder, FieldAtExactMaxLengthIsNotRejected)
{
    // A ClOrdID of exactly 20 bytes — the dictionary max, not one past it —
    // must decode successfully: the bound is inclusive.
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        using FixMessageHandler::handle;

        bool found = false;

        Result handle(NewOrderSingleDecoder& order)
        {
            EXPECT_EQ(std::string(20, 'C'), toString(order.clOrdID().value()));
            found = true;
            return Result::Success;
        }
    } app;

    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=134" SOH "35=D" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=1" SOH "52=20260613-19:26:13.959" SOH
        "11=CCCCCCCCCCCCCCCCCCCC" SOH "21=1" SOH "55=AAPL" SOH "54=1" SOH
        "60=20260613-19:26:13.959" SOH "38=100" SOH "40=2" SOH "10=061" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::Success, status) << name(status);
    ASSERT_TRUE(app.found);
}

TEST(MessageDecoder, SenderCompIdOverLengthIsNotFlaggedAsInvalidLength)
{
    // SenderCompID(49) is excluded from the generic length guard on purpose:
    // an 11-byte Sender against session.xml's length="8" can never match a
    // configured SessionContext, so validateSession()'s own comparison already
    // rejects it correctly (and, unlike a blanket length check, preserves this
    // as an identity failure rather than a generic content one). Confirms the
    // generator's exclusion — see generateCheckRequired in FixGenerator.cpp.
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    SessionContext context{"FIXT.1.1", "SENDER", "TARGET"};
    struct AppHandler : FixMessageHandler<AppHandler>{} app;
    app.setSessionContext(context);
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=125" SOH "35=D" SOH "49=SENDERSENDE" SOH "56=TARGET" SOH
        "34=1" SOH "52=20260613-19:26:13.959" SOH
        "11=ORDER1" SOH "21=1" SOH "55=AAPL" SOH "54=1" SOH "60=20260613-19:26:13.959" SOH
        "38=100" SOH "40=2" SOH "10=029" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::InvalidSenderCompId, status) << name(status);
    EXPECT_EQ(49u, app.lastFailedTag());
}

TEST(MessageDecoder, NumericFieldOverLength)
{
    // OrderQty(38) is uint32 with no dictionary length="" — the generator falls back to
    // uint32's default max width (10 digits, "4294967295"). 11 digits is one past it.
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    struct AppHandler : FixMessageHandler<AppHandler>{} app;
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=128" SOH "35=D" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=1" SOH "52=20260613-19:26:13.959" SOH
        "11=ORDER1" SOH "21=1" SOH "55=AAPL" SOH "54=1" SOH "60=20260613-19:26:13.959" SOH
        "38=12345678901" SOH "40=2" SOH "10=094" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::InvalidLength, status) << name(status);
    EXPECT_EQ(38u, app.lastFailedTag());
}

TEST(MessageDecoder, NumericFieldAtExactMaxLengthIsNotRejected)
{
    // OrderQty at exactly 10 digits (UINT32_MAX) — the bound is inclusive.
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    struct AppHandler : FixMessageHandler<AppHandler>{} app;
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=127" SOH "35=D" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=1" SOH "52=20260613-19:26:13.959" SOH
        "11=ORDER1" SOH "21=1" SOH "55=AAPL" SOH "54=1" SOH "60=20260613-19:26:13.959" SOH
        "38=4294967295" SOH "40=2" SOH "10=056" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::Success, status) << name(status);
}

TEST(MessageDecoder, OptionalDateOnlyFieldOverLength)
{
    // TradeDate(75) is dateonly with no dictionary length="" — default max width is 8
    // ("YYYYMMDD"). 9 digits is one past it, exercising the optional-field loop.
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    struct AppHandler : FixMessageHandler<AppHandler>{} app;
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=133" SOH "35=D" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=1" SOH "52=20260613-19:26:13.959" SOH
        "11=ORDER1" SOH "21=1" SOH "55=AAPL" SOH "54=1" SOH "60=20260613-19:26:13.959" SOH
        "38=100" SOH "40=2" SOH "75=202606133" SOH "10=030" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::InvalidLength, status) << name(status);
    EXPECT_EQ(75u, app.lastFailedTag());
}

TEST(MessageDecoder, DecimalFieldIsNotLengthChecked)
{
    // Decimal (Price(44)) is deliberately excluded from the length guard — FIX places no
    // max digit count on it, unlike the integer/temporal categories. Confirms the
    // generator's exclusion — see hasLengthLimit in FixGenerator.cpp.
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    struct AppHandler : FixMessageHandler<AppHandler>{} app;
    const auto message = utils::makeSpan(
        "8=FIXT.1.1" SOH "9=154" SOH "35=D" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=1" SOH "52=20260613-19:26:13.959" SOH
        "11=ORDER1" SOH "21=1" SOH "55=AAPL" SOH "54=1" SOH "60=20260613-19:26:13.959" SOH
        "38=100" SOH "40=2" SOH "44=123456789012345678901234567890" SOH "10=125" SOH);
    auto [processed, status] = decoder.parse(message, app);
    ASSERT_EQ(message.size(), processed);
    ASSERT_EQ(Result::Success, status) << name(status);
}

TEST(MessageDecoder, InvalidUTCTimestamp)
{
    // Logon with invalid SendingTime (hour 25)
    {
        PayloadDecoder<Protocol::FIXT_1_1> decoder;
        struct AppHandler : FixMessageHandler<AppHandler>
        {
            using FixMessageHandler::handle;

            Result handle(LogonDecoder& logon)
            {
                EXPECT_FALSE(logon.sendingTime().has_value());
                EXPECT_EQ(Result::InvalidLength, logon.sendingTime().error());
                return Result::Success;
            }
        } app;
        const auto message = utils::makeSpan(
            "8=FIXT.1.1" SOH "9=0067" SOH "35=A" SOH "49=SENDER" SOH "56=TARGET" SOH
            "34=1" SOH "52=20260613-25:26:13.959" SOH "98=0" SOH "108=30" SOH "10=071" SOH);
        auto [processed, status] = decoder.parse(message, app);
        ASSERT_EQ(message.size(), processed);
        ASSERT_EQ(Result::Success, status);
    }
    // NOS with invalid TransactTime (hour 25), invalid DateOnly (month 13),
    // and invalid TimeOnly (minute 60)
    {
        PayloadDecoder<Protocol::FIXT_1_1> decoder;
        struct AppHandler : FixMessageHandler<AppHandler>
        {
            using FixMessageHandler::handle;

            Result handle(NewOrderSingleDecoder& order)
            {
                EXPECT_FALSE(order.transactTime().has_value());
                EXPECT_EQ(Result::InvalidLength, order.transactTime().error());
                EXPECT_FALSE(order.tradeDate().has_value());
                EXPECT_EQ(Result::InvalidLength, order.tradeDate().error());
                EXPECT_FALSE(order.maturityTime().has_value());
                EXPECT_EQ(Result::InvalidLength, order.maturityTime().error());
                return Result::Success;
            }
        } app;
        const auto message = utils::makeSpan(
            "8=FIXT.1.1" SOH "9=0159" SOH "35=D" SOH "49=SENDER" SOH "56=TARGET" SOH
            "34=1" SOH "52=20260613-19:26:13.959" SOH
            "11=ORDER1" SOH "21=1" SOH "55=AAPL" SOH "54=1" SOH "60=20260613-25:00:00.000" SOH
            "38=100" SOH "40=2" SOH "44=15000" SOH
            "75=20261301" SOH "1079=12:60:00.000" SOH "10=254" SOH);
        auto [processed, status] = decoder.parse(message, app);
        ASSERT_EQ(message.size(), processed);
        ASSERT_EQ(Result::Success, status);
    }
}

// Required and optional fields are found by a stored index, wherever they are.
TEST(MessageDecoder, FieldsBeyondIndex127)
{
    std::string body = "35=D" SOH "49=S" SOH "56=T" SOH "34=1" SOH "52=20260613-19:26:13.959" SOH;
    for (int i = 0; i < 150; ++i)
    {
        body += "9999=x" SOH;
    }
    body += "11=ORDER1" SOH "21=1" SOH "55=AAPL" SOH "54=1" SOH "60=20260613-19:26:13.959" SOH "38=100" SOH
        "40=2" SOH "44=99.5" SOH;
    std::string message = "8=FIXT.1.1" SOH "9=" + std::to_string(body.size()) + SOH + body;
    uint32_t sum = 0;
    for (const auto byte : message)
    {
        sum += static_cast<uint8_t>(byte);
    }
    const auto checkSum = std::to_string(sum & 0xff);
    message += "10=" + std::string(3 - checkSum.size(), '0') + checkSum + SOH;

    struct AppHandler : FixMessageHandler<AppHandler>
    {
        using FixMessageHandler::handle;
        bool handled = false;
        Result handle(NewOrderSingleDecoder& order)
        {
            handled = true;
            EXPECT_EQ("ORDER1", order.clOrdID().value_or(std::string_view{}));
            EXPECT_EQ(100U, order.orderQty().value_or(0));
            EXPECT_TRUE(order.price().has_value());
            return Result::Success;
        }
    } app;
    const std::vector<uint8_t> buffer(message.begin(), message.end());
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    const auto [processed, status] = decoder.parse(Buffer{buffer.data(), buffer.size()}, app);
    ASSERT_EQ(Result::Success, status) << name(status);
    ASSERT_TRUE(app.handled);
}

TEST(MessageDecoder, InvalidMandatoryFields)
{
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    struct AppHandler : FixMessageHandler<AppHandler>{} app;
    {
        const auto message =
            utils::makeSpan("666=FIXT.1.1" SOH);
        auto[processed, status] = decoder.parse(message, app);
        ASSERT_EQ(0UL, processed);
        ASSERT_EQ(Result::MessageFragment, status) << name(status);
    }
    {
        const auto message =
            utils::makeSpan("8=FIXT.1.1" SOH "666=66" SOH "666=66" SOH "666=66" SOH);
        auto[processed, status] = decoder.parse(message, app);
        ASSERT_EQ(0UL, processed);
        ASSERT_EQ(Result::MessageFragment, status) << name(status);
    }
    {
        const auto message =
            utils::makeSpan("8=FIXT.1.1" SOH "9=35" SOH "52=101112.123" SOH
            "666=66" SOH "666=66" SOH "666=66" SOH "10=043" SOH);
        auto[processed, status] = decoder.parse(message, app);
        ASSERT_EQ(message.size(), processed);
        ASSERT_EQ(Result::InvalidMessageTypeTag, status) << name(status);
    }
    {
        const auto message =
            utils::makeSpan("8=FIXT.1.1" SOH "666=66" SOH "35=66" SOH "666=66" SOH
            "666=66" SOH "666=66" SOH "10=043" SOH);
        auto[processed, status] = decoder.parse(message, app);
        ASSERT_EQ(message.size(), processed);
        ASSERT_EQ(Result::InvalidBodyLengthTag, status) << name(status);
    }
    {
        const auto message =
            utils::makeSpan("8=FIXT.1.1" SOH "9=666" SOH "35=66" SOH "666=66" SOH
            "666=66" SOH "666=66" SOH "10=043" SOH);
        auto[processed, status] = decoder.parse(message, app);
        ASSERT_EQ(message.size(), processed);
        ASSERT_EQ(Result::InvalidBodyLength, status) << name(status);
    }
    {
        const auto message =
            utils::makeSpan("8=FIXT.1.1" SOH "9=28" SOH "666=66" SOH "666=66" SOH
            "666=66" SOH "666=66" SOH "10=063" SOH);
        auto[processed, status] = decoder.parse(message, app);
        ASSERT_EQ(message.size(), processed);
        ASSERT_EQ(Result::InvalidMessageTypeTag, status) << name(status);
    }
    {
        const auto message =
            utils::makeSpan("8=FIXT.1.1" SOH "9=48" SOH "35=66" SOH "666=66" SOH
            "666=66" SOH "666=66" SOH "11=043" SOH "                     ");
        auto[processed, status] = decoder.parse(message, app);
        ASSERT_EQ(0UL, processed);
        ASSERT_EQ(Result::InvalidCheckSumTag, status) << name(status);
    }
    {
        const auto message =
            utils::makeSpan("8=FIX.4.3" SOH "9=0067" SOH "35=A" SOH "49=SENDER" SOH "56=TARGET" SOH
            "34=1" SOH "52=20260613-25:26:13.959" SOH "98=0" SOH "108=30" SOH "10=071" );
        auto[processed, status] = decoder.parse(message, app);
        ASSERT_EQ(0UL, processed);
        ASSERT_EQ(Result::InvalidBeginString, status) << name(status);
    }
}

struct MemoryStream : std::streambuf
{
    MemoryStream(const uint8_t* data, std::size_t size)
    {
        auto* char_data = reinterpret_cast<char*>(const_cast<uint8_t*>(data));
        setg(char_data, char_data, char_data + size);
    }
};

class MemoryIstream : private MemoryStream, public std::istream {
    size_t remaining;

public:
    MemoryIstream(const uint8_t* data, std::size_t size) :
        MemoryStream(data, size), std::istream(static_cast<MemoryStream*>(this)), remaining{size}
    {
    }

    int32_t read(size_t position, size_t capacity, uint8_t* buffer)
    {
        if (remaining <= 0)
        {
            return -1;
        }
        std::istream::read(reinterpret_cast<char*>(buffer + position), capacity);
        int32_t bytes = gcount();
        remaining -= bytes;
        return  bytes + position;
    }
};

TEST(MessageDecoder, FragmentHandler)
{
    PayloadDecoder<Protocol::FIXT_1_1> decoder;
    uint8_t data[] = "8=FIXT.1.1" SOH "9=0067" SOH "35=4" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=5" SOH "52=20260613-19:26:13.959" SOH "123=Y" SOH "36=10" SOH "10=093" SOH
        "8=FIXT.1.1" SOH "9=0067" SOH "35=4" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=6" SOH "52=20260613-19:26:13.959" SOH "123=Y" SOH "36=10" SOH "10=094" SOH
        "8=FIXT.1.1" SOH "9=0067" SOH "35=4" SOH "49=SENDER" SOH "56=TARGET" SOH
        "34=7" SOH "52=20260613-19:26:13.959" SOH "123=Y" SOH "36=10" SOH "10=095" SOH;
    MemoryIstream stream(static_cast<uint8_t*>(data), sizeof(data));

    int32_t compacts = 0;
    struct AppHandler : FixMessageHandler<AppHandler>
    {
        int32_t count = 0;
        using FixMessageHandler::handle;
        Result handle(SequenceResetDecoder&)
        {
            ++count;
            return Result::Success;
        }
    } app;

    uint8_t buffer[200];
    ParseResult result{};
    int32_t position = 0;
    int32_t limit = stream.read(0, sizeof(buffer), buffer);
    while (position < limit)
    {
        std::span span(buffer + position, limit - position);
        result = decoder.parse(span, app);
        position += result.m_processed;
        if (result.m_status == Result::MessageFragment)
        {
            int32_t remaining = limit - position;
            std::memcpy(buffer, buffer + position, remaining);
            position = 0;
            limit = stream.read(remaining, sizeof(buffer) - remaining, buffer);
            ++compacts;
        }
    }
    ASSERT_EQ(3, app.count);
    ASSERT_EQ(2, compacts);
}
}
