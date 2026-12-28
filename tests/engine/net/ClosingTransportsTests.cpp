#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <semaphore>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"
#include "engine/net/ClosingTransports.h"
#include "engine/net/SessionTransport.h"

namespace {
using namespace gdl;

struct Gate {
    static constexpr std::chrono::seconds kGiveUp{30};
    std::binary_semaphore opened{0};
    std::binary_semaphore left{0};
    std::atomic<bool> gone = false;

    void open() { opened.release(); }
    bool leaves() { return left.try_acquire_for(kGiveUp); }
};

class GatedTransport final : public SessionTransport {
public:
    explicit GatedTransport(Gate& gate) : m_gate(gate) {}
    ~GatedTransport() override {
        static_cast<void>(m_gate.opened.try_acquire_for(Gate::kGiveUp));
        m_gate.gone = true;
        m_gate.left.release();
    }
    GDL_NON_COPYABLE_NON_MOVABLE(GatedTransport);

    Phase phase() const override { return Phase::Ready; }
    std::string invitation() const override { return {}; }
    std::string error() const override { return {}; }
    SendResult send([[maybe_unused]] Connection connection,
                    [[maybe_unused]] std::span<const u8> bytes,
                    [[maybe_unused]] Delivery delivery) override {
        return SendResult::Disconnected;
    }
    std::vector<Event> poll() override { return {}; }
    std::optional<Statistics> statistics([[maybe_unused]] Connection connection) const override {
        return std::nullopt;
    }
    void close([[maybe_unused]] Connection connection) override {}

private:
    Gate& m_gate;
};

TEST_CASE("Handing a transport over returns while the transport is still closing",
          "[closing-transports]") {
    Gate gate;
    ClosingTransports closing;
    closing.adopt(std::make_unique<GatedTransport>(gate));
    CHECK_FALSE(gate.gone);
    gate.open();
    CHECK(gate.leaves());
}

TEST_CASE("The owner's end waits until its transport is gone", "[closing-transports]") {
    Gate gate;
    std::binary_semaphore ending{0};
    const std::jthread keeper([&gate, &ending] {
        ending.acquire();
        gate.open();
    });
    {
        ClosingTransports closing;
        closing.adopt(std::make_unique<GatedTransport>(gate));
        CHECK_FALSE(gate.gone);
        ending.release();
    }
    CHECK(gate.gone);
}

TEST_CASE("A second transport closes while the first is still held", "[closing-transports]") {
    Gate first;
    Gate second;
    ClosingTransports closing;
    closing.adopt(std::make_unique<GatedTransport>(first));
    closing.adopt(std::make_unique<GatedTransport>(second));
    second.open();
    CHECK(second.leaves());
    CHECK_FALSE(first.gone);
    first.open();
    CHECK(first.leaves());
}

TEST_CASE("A game that never opened a transport hands nothing over", "[closing-transports]") {
    ClosingTransports closing;
    CHECK_NOTHROW(closing.adopt(nullptr));
}
}
