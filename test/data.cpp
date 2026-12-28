//=======================================================================
// Copyright Baptiste Wicht 2019-2024.
// Distributed under the MIT License.
// (See accompanying file LICENSE or copy at
//  http://opensource.org/licenses/MIT)
//=======================================================================

#include "doctest.h"

#include "data.hpp"

// These tests read stock-data, they must run from the root of the repository

namespace {

swr::data_vector small_data() {
    return {"small", {{11, 2000, 1.0f}, {12, 2000, 2.0f}, {1, 2001, 3.0f}, {2, 2001, 4.0f}}};
}

} // namespace

TEST_CASE("data/lookup") {
    auto data = small_data();

    CHECK(swr::get_value(data, 2001, 1) == 3.0f);
    CHECK(swr::get_start(data, 2000, 12)->value == 2.0f);
    CHECK(swr::get_start_hint(data.begin() + 1, data, 2001, 2)->value == 4.0f);

    CHECK(swr::is_start_valid(data, 2000, 11));
    CHECK_FALSE(swr::is_start_valid(data, 2000, 1));
    CHECK_FALSE(swr::is_start_valid(data, 2002, 1));
}

TEST_CASE("data/lookup/out_of_range") {
    auto data = small_data();

    CHECK(swr::get_value(data, 1999, 1) == 0.0f);
    CHECK(swr::get_start(data, 1999, 1) == data.begin());
}

TEST_CASE("data/load_value") {
    const auto raw  = swr::load_value_direct("us_stocks");
    const auto data = swr::load_value("us_stocks");

    REQUIRE(raw.size() > 12);
    REQUIRE(data.size() > 12);

    // Only full years are kept
    CHECK(data.size() % 12 == 0);
    CHECK(data.front().month == 1);
    CHECK(data.back().month == 12);

    // The first month has no return, then these are the returns between months
    CHECK(data[0].value == 1.0f);
    CHECK(data[1].value == doctest::Approx(raw[1].value / raw[0].value));
    CHECK(data[2].value == doctest::Approx(raw[2].value / raw[1].value));
}

TEST_CASE("data/months_are_contiguous") {
    for (const std::string name : {"us_stocks", "us_bonds", "ex_us_stocks", "commodities", "gold", "cash", "ch_stocks", "ch_bonds", "ch_houses", "ch_apartments",
                             "ch_buildings", "legacy_ch_stocks", "us_inflation", "ch_inflation", "usd_chf"}) {
        CAPTURE(name);

        const auto data = swr::load_value(name);
        REQUIRE_FALSE(data.empty());

        size_t errors = 0;
        for (size_t i = 0; i < data.size(); ++i) {
            const bool valid = data[i].month == 1 + i % 12 && data[i].year == data.front().year + i / 12 && data[i].value > 0.0f;
            errors += valid ? 0 : 1;
        }

        CHECK(errors == 0);
    }
}

TEST_CASE("data/unknown") {
    CHECK(swr::load_value("does_not_exist").empty());
    CHECK(swr::load_values({{"does_not_exist", 100.0f, 100.0f}}).empty());
    CHECK(swr::load_inflation({}, "does_not_exist").empty());
    CHECK(swr::load_exchange("does_not_exist").empty());
    CHECK(swr::load_exchange_inv("does_not_exist").empty());
}

TEST_CASE("data/leverage") {
    const auto values = swr::load_values({{"us_stocks", 50.0f, 50.0f}, {"us_stocks_l2", 50.0f, 50.0f}});
    REQUIRE(values.size() == 2);

    // Twice the return, minus the drag of 0.25%
    CHECK(values[1][1].value == doctest::Approx(1.0f + 2.0f * (values[0][1].value - 1.0f) - 0.0025f));
}

TEST_CASE("data/x2") {
    const auto values = swr::load_values({{"us_stocks", 50.0f, 50.0f}, {"us_stocks_x2", 50.0f, 50.0f}});
    REQUIRE(values.size() == 2);

    const auto& single = values[0];
    const auto& twice  = values[1];
    const auto  n      = single.size();

    // The copy is added before the original data
    REQUIRE(twice.size() == 2 * n);
    CHECK(twice.back().year == single.back().year);
    CHECK(twice[n].year == single.front().year);
    CHECK(twice[n - 1].year == single.front().year - 1);
    CHECK(twice[n - 1].month == 12);
    CHECK(twice.front().year == single.front().year - n / 12);
    CHECK(twice.front().month == 1);
    CHECK(twice[1].value == single[1].value);
    CHECK(twice[n + 1].value == single[1].value);
}

TEST_CASE("data/no_inflation") {
    const auto values    = swr::load_values({{"us_stocks", 100.0f, 100.0f}});
    const auto inflation = swr::load_inflation(values, "no_inflation");

    REQUIRE(inflation.size() == values[0].size());
    CHECK(inflation.front().year == values[0].front().year);
    CHECK(inflation[1].value == 1.0f);
    CHECK(inflation.back().value == 1.0f);
}

TEST_CASE("data/exchange_inverse") {
    const auto exchange = swr::load_exchange("usd_chf");
    const auto inverse  = swr::load_exchange_inv("usd_chf");

    REQUIRE_FALSE(exchange.empty());
    REQUIRE(exchange.size() == inverse.size());

    size_t errors = 0;
    for (size_t i = 0; i < exchange.size(); ++i) {
        errors += exchange[i].value * inverse[i].value == doctest::Approx(1.0f).epsilon(0.0001) ? 0 : 1;
    }

    CHECK(errors == 0);
}
