#pragma once
#include "Json.hpp"
#include "RiskGateway.hpp"
#include <limits>
#include <stdexcept>

namespace quant {
inline std::uint64_t unsignedField(const Json& value, const char* key,
                                   std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max()) {
    const auto& field = value.at(key);
    if (!field.is_number_integer() || (!field.is_number_unsigned() && field.get<std::int64_t>() < 0))
        throw std::invalid_argument(std::string("invalid unsigned field: ") + key);
    const auto result = field.get<std::uint64_t>();
    if (result > maximum) throw std::invalid_argument(std::string("field exceeds limit: ") + key);
    return result;
}
inline std::int64_t signedField(const Json& value, const char* key) {
    const auto& field = value.at(key);
    if (!field.is_number_integer() || (field.is_number_unsigned() &&
        field.get<std::uint64_t>() > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())))
        throw std::invalid_argument(std::string("invalid signed field: ") + key);
    return field.get<std::int64_t>();
}
inline Json encodeOrder(const Order& order) {
    return {{"id",order.id},{"side",order.side == Side::Buy ? "buy" : "sell"},
            {"price_ticks",order.priceTicks},{"quantity",order.quantity},{"timestamp",order.timestamp}};
}
inline Order decodeOrder(const Json& value) {
    const auto side = value.at("side").get<std::string>();
    if (side != "buy" && side != "sell") throw std::invalid_argument("invalid order side");
    Order order{unsignedField(value,"id"),side == "buy" ? Side::Buy : Side::Sell,
                signedField(value,"price_ticks"),static_cast<std::uint32_t>(unsignedField(value,"quantity",UINT32_MAX)),
                unsignedField(value,"timestamp")};
    if (!order.id || !order.quantity || order.priceTicks <= 0) throw std::invalid_argument("invalid stored order");
    return order;
}
inline Json encodeOrders(const std::vector<Order>& orders) {
    Json result = Json::array();
    for (const auto& order : orders) result.push_back(encodeOrder(order));
    return result;
}
inline std::vector<Order> decodeOrders(const Json& values) {
    if (!values.is_array() || values.size() > 100000) throw std::invalid_argument("invalid order array");
    std::vector<Order> result;
    for (const auto& value : values) result.push_back(decodeOrder(value));
    return result;
}
inline Json encodeFill(const Fill& fill) {
    return {{"execution_id",fill.executionId},{"order_id",fill.orderId},
            {"price_ticks",fill.priceTicks},{"quantity",fill.quantity}};
}
inline Fill decodeFill(const Json& value) {
    Fill fill{unsignedField(value,"execution_id"),unsignedField(value,"order_id"),signedField(value,"price_ticks"),
              static_cast<std::uint32_t>(unsignedField(value,"quantity",UINT32_MAX))};
    if (!fill.executionId || !fill.orderId || fill.priceTicks <= 0 || !fill.quantity)
        throw std::invalid_argument("invalid stored fill");
    return fill;
}
}
