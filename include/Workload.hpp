#pragma once
#include "OrderBook.hpp"
#include <stdexcept>

namespace quant {
enum class EventKind { Submit, Cancel, Replace };
struct InputEvent {
    EventKind kind{};
    Order order;
    OrderType type{OrderType::Limit};
    TimeInForce tif{TimeInForce::GTC};
    bool operator==(const InputEvent&) const = default;
};
struct EventOutcome {
    bool rejected{}, affected{};
    ExecutionReport report;
    bool operator==(const EventOutcome&) const = default;
};
std::vector<InputEvent> makeWorkload(std::size_t count, std::uint64_t seed, bool includeInvalid = false);

template<class Book>
EventOutcome applyEvent(Book& book, const InputEvent& event) {
    EventOutcome result;
    try {
        switch (event.kind) {
            case EventKind::Submit:
                result.report = book.submit(event.order, event.type, event.tif);
                result.affected = true;
                break;
            case EventKind::Cancel:
                result.affected = book.cancel(event.order.id);
                break;
            case EventKind::Replace:
                if (auto report = book.replace(event.order.id, event.order.priceTicks, event.order.quantity, event.order.timestamp)) {
                    result.report = *report;
                    result.affected = true;
                }
                break;
        }
    } catch (const std::invalid_argument&) { result.rejected = true; }
    return result;
}
}
