#include "OrderBook.hpp"

#include <gtest/gtest.h>
#include <limits>
#include <stdexcept>

using quant::Order;
using quant::OrderBook;
using quant::Side;

TEST(OrderBook, OriginalPartialFillAndCancelExample) {
    OrderBook book;

    auto trades = book.submitLimit(Order{1, Side::Sell, 10100, 100, 1});
    EXPECT_TRUE(trades.empty());
    EXPECT_EQ(book.liveOrderCount(), 1U);

    trades = book.submitLimit(Order{2, Side::Sell, 10100, 50, 2});
    EXPECT_TRUE(trades.empty());
    EXPECT_EQ(book.askLevels(1).front().quantity, 150U);
    EXPECT_EQ(book.askLevels(1).front().orderCount, 2U);

    trades = book.submitLimit(Order{3, Side::Buy, 10100, 120, 3});
    ASSERT_EQ(trades.size(), 2U);
    EXPECT_EQ(trades[0].restingId, 1U);
    EXPECT_EQ(trades[0].quantity, 100U);
    EXPECT_EQ(trades[1].restingId, 2U);
    EXPECT_EQ(trades[1].quantity, 20U);
    EXPECT_EQ(book.askLevels(1).front().quantity, 30U);
    EXPECT_EQ(book.liveOrderCount(), 1U);

    trades = book.submitLimit(Order{4, Side::Buy, 10090, 10, 4});
    EXPECT_TRUE(trades.empty());
    ASSERT_TRUE(book.top().bestBid);
    EXPECT_EQ(book.top().bestBid->priceTicks, 10090);

    EXPECT_TRUE(book.cancel(4));
    EXPECT_FALSE(book.cancel(404));
    EXPECT_FALSE(book.top().bestBid);
    EXPECT_EQ(book.totalTradedQuantity(), 120U);
    EXPECT_FALSE(book.invariantViolation());
}

TEST(OrderBook, PricePriorityOverridesArrivalAndClientTimestamp) {
    OrderBook book;
    book.submitLimit({1, Side::Sell, 105, 5, 1});
    book.submitLimit({2, Side::Sell, 100, 5, 200});
    book.submitLimit({3, Side::Sell, 100, 5, 0});
    const auto report = book.submit({4, Side::Buy, 110, 12, 0});
    EXPECT_EQ(report.trades, (std::vector<quant::Trade>{{4,2,100,5},{4,3,100,5},{4,1,105,2}}));
    EXPECT_EQ(report.filledQuantity, 12U);
    EXPECT_FALSE(book.invariantViolation());
}

TEST(OrderBook, SellSweepsHighestBidFirstAndRestsRemainder) {
    OrderBook book;
    book.submitLimit({1, Side::Buy, 100, 3, 0});
    book.submitLimit({2, Side::Buy, 105, 4, 0});
    const auto report = book.submit({3, Side::Sell, 99, 10, 0});
    EXPECT_EQ(report.trades, (std::vector<quant::Trade>{{3,2,105,4},{3,1,100,3}}));
    EXPECT_EQ(report.restingQuantity, 3U);
    EXPECT_EQ(report.canceledQuantity, 0U);
    ASSERT_TRUE(book.find(3));
    EXPECT_EQ(book.find(3)->quantity, 3U);
}

TEST(OrderBook, MarketRemainderNeverRests) {
    OrderBook book;
    book.submitLimit({1, Side::Sell, 100, 3, 0});
    const auto report = book.submit({2, Side::Buy, 0, 8, 0}, quant::OrderType::Market);
    EXPECT_EQ(report.filledQuantity, 3U);
    EXPECT_EQ(report.canceledQuantity, 5U);
    EXPECT_EQ(book.liveOrderCount(), 0U);
    EXPECT_EQ(book.submit({3, Side::Sell, 0, 8, 0}, quant::OrderType::Market).canceledQuantity, 8U);
}

TEST(OrderBook, IOCPreservesLimitAndCancelsUnfilledQuantity) {
    OrderBook book;
    book.submitLimit({1, Side::Sell, 100, 3, 0});
    book.submitLimit({2, Side::Sell, 101, 3, 0});
    const auto report = book.submit({3, Side::Buy, 100, 8, 0}, quant::OrderType::Limit, quant::TimeInForce::IOC);
    EXPECT_EQ(report.filledQuantity, 3U);
    EXPECT_EQ(report.canceledQuantity, 5U);
    EXPECT_EQ(report.restingQuantity, 0U);
    EXPECT_EQ(book.liveOrderCount(), 1U);
}

TEST(OrderBook, InvalidInputLeavesStateUnchanged) {
    OrderBook book;
    book.submitLimit({1, Side::Buy, 100, 2, 0});
    const auto before = book.snapshot();
    const auto fingerprint = book.stateHash();
    EXPECT_THROW(book.submit({1, Side::Sell, 100, 2, 0}), std::invalid_argument);
    EXPECT_THROW(book.submit({0, Side::Sell, 100, 2, 0}), std::invalid_argument);
    EXPECT_THROW(book.submit({2, Side::Sell, 100, 0, 0}), std::invalid_argument);
    EXPECT_THROW(book.submit({2, Side::Sell, -1, 2, 0}), std::invalid_argument);
    EXPECT_THROW(book.submit({2, static_cast<Side>(99), 100, 2, 0}), std::invalid_argument);
    EXPECT_THROW(book.submit({2, Side::Sell, 100, 2, 0}, quant::OrderType::Market), std::invalid_argument);
    EXPECT_THROW(book.submit({2, Side::Sell, 100, 2, 0}, static_cast<quant::OrderType>(99)), std::invalid_argument);
    EXPECT_THROW(book.submit({2, Side::Sell, 100, 2, 0}, quant::OrderType::Limit, static_cast<quant::TimeInForce>(99)), std::invalid_argument);
    EXPECT_EQ(book.snapshot(), before);
    EXPECT_EQ(book.stateHash(), fingerprint);
    EXPECT_EQ(book.totalTradedQuantity(), 0U);
}

TEST(OrderBook, AcceptedReplaceLosesPriorityAndInvalidReplacePreservesOrder) {
    OrderBook book;
    book.submitLimit({1, Side::Sell, 100, 5, 0});
    book.submitLimit({2, Side::Sell, 100, 5, 1});
    const auto before = book.snapshot();
    EXPECT_THROW(book.replace(1, 0, 5, 2), std::invalid_argument);
    EXPECT_THROW(book.replace(1, 100, 0, 2), std::invalid_argument);
    EXPECT_EQ(book.snapshot(), before);
    ASSERT_TRUE(book.replace(1, 100, 4, 2));
    EXPECT_FALSE(book.replace(404, 100, 4, 2));
    const auto trades = book.submitLimit({3, Side::Buy, 100, 6, 3});
    EXPECT_EQ(trades, (std::vector<quant::Trade>{{3,2,100,5},{3,1,100,1}}));
}

TEST(OrderBook, ReplaceMayCrossTheOtherSide) {
    OrderBook book;
    book.submitLimit({1, Side::Buy, 100, 5, 0});
    book.submitLimit({2, Side::Sell, 105, 5, 0});
    const auto report = book.replace(1, 105, 3, 5);
    ASSERT_TRUE(report);
    EXPECT_EQ(report->filledQuantity, 3U);
    EXPECT_FALSE(book.find(1));
    EXPECT_FALSE(book.invariantViolation());
}

TEST(OrderBook, MiddleCancelRetainsOtherOrdersAndEmptyLevelsDisappear) {
    OrderBook book;
    for (std::uint64_t id = 1; id <= 3; ++id) book.submitLimit({id, Side::Buy, 100, 5, id});
    EXPECT_TRUE(book.cancel(2));
    const auto trades = book.submitLimit({4, Side::Sell, 100, 10, 4});
    EXPECT_EQ(trades, (std::vector<quant::Trade>{{4,1,100,5},{4,3,100,5}}));
    EXPECT_TRUE(book.snapshot().empty());
    EXPECT_TRUE(book.bidLevels(0).empty());
    EXPECT_TRUE(book.askLevels(10).empty());
    EXPECT_FALSE(book.cancel(1));
    EXPECT_FALSE(book.invariantViolation());
}

TEST(OrderBook, LargeQuantitiesAggregateWithout32BitOverflow) {
    OrderBook book;
    const auto quantity = std::numeric_limits<std::uint32_t>::max();
    book.submitLimit({1, Side::Buy, 100, quantity, 0});
    book.submitLimit({2, Side::Buy, 100, quantity, 1});
    ASSERT_TRUE(book.top().bestBid);
    EXPECT_EQ(book.top().bestBid->quantity, 2ULL * quantity);
    EXPECT_EQ(book.submit({3, Side::Sell, 100, quantity, 2}).filledQuantity, quantity);
    EXPECT_FALSE(book.invariantViolation());
}

TEST(Price, FormatsNegativeFractionAndMinimumInteger) {
    EXPECT_EQ(quant::formatPrice(-1), "-0.01");
    EXPECT_EQ(quant::formatPrice(10125), "101.25");
    EXPECT_EQ(quant::formatPrice(std::numeric_limits<std::int64_t>::min()), "-92233720368547758.08");
}
