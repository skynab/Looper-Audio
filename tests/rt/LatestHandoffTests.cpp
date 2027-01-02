#include <catch2/catch_test_macros.hpp>

#include <rt/LatestHandoff.h>

#include <atomic>
#include <memory>
#include <thread>

using looper::rt::LatestHandoff;

namespace
{
std::atomic<int> alive { 0 };

struct Item
{
    explicit Item(int v) : value(v) { ++alive; }
    ~Item() { --alive; }
    int value;
};
}

TEST_CASE("A hand-over holds only the newest, however many are submitted", "[rt]")
{
    {
        LatestHandoff<Item> handoff;
        REQUIRE(handoff.take() == nullptr);

        for (int i = 0; i < 100; ++i)
        {
            const auto replaced = handoff.submit(std::make_unique<Item>(i));
            REQUIRE((replaced == nullptr) == (i == 0));
            if (replaced != nullptr)
                REQUIRE(replaced->value == i - 1);
        }

        const std::unique_ptr<Item> taken(handoff.take());
        REQUIRE(taken != nullptr);
        REQUIRE(taken->value == 99);
        REQUIRE(handoff.take() == nullptr);

        handoff.submit(std::make_unique<Item>(100)); // never taken
    }
    REQUIRE(alive == 0);
}

TEST_CASE("A hand-over between threads loses nothing and ends on the newest", "[rt]")
{
    constexpr int kCount = 50000;
    int           replaced = 0, taken = 0, last = -1;
    bool          ordered = true;
    {
        LatestHandoff<Item> handoff;
        std::thread         submitter([&]
        {
            for (int i = 0; i < kCount; ++i)
                if (handoff.submit(std::make_unique<Item>(i)) != nullptr)
                    ++replaced;
        });
        while (last != kCount - 1)
            if (const std::unique_ptr<Item> item(handoff.take()); item != nullptr)
            {
                ordered = ordered && item->value > last;
                last    = item->value;
                ++taken;
            }
        submitter.join();
    }
    REQUIRE(ordered);
    REQUIRE(replaced + taken == kCount);
    REQUIRE(alive == 0);
}
