//=======================================================================
// Copyright Baptiste Wicht 2019-2024.
// Distributed under the MIT License.
// (See accompanying file LICENSE or copy at
//  http://opensource.org/licenses/MIT)
//=======================================================================

#include <algorithm>

#include "doctest.h"

#include "utils.hpp"

TEST_CASE("utils/parse_args") {
    const char* argv[] = {"swr_calculator", "server", "80"};

    const auto args = swr::parse_args(3, argv);

    REQUIRE(args.size() == 2);
    CHECK(args[0] == "server");
    CHECK(args[1] == "80");
    CHECK(swr::parse_args(1, argv).empty());
}

TEST_CASE("utils/percentile") {
    const std::vector<float> values{1, 2, 3, 4, 5, 6, 7, 8, 9, 10};

    CHECK(swr::percentile(values, 0) == 1.0f);
    CHECK(swr::percentile(values, 50) == 6.0f);
    CHECK(swr::percentile(values, 100) == 10.0f);
    CHECK(swr::percentile({42.0f}, 50) == 42.0f);
}

TEST_CASE("utils/exchange_rates") {
    swr::scenario scenario;
    scenario.portfolio = swr::parse_portfolio("us_stocks:50;ch_stocks:50;", false);
    scenario.values    = swr::load_values(scenario.portfolio);
    REQUIRE(scenario.values.size() == 2);

    SUBCASE("usd") {
        REQUIRE(swr::prepare_exchange_rates(scenario, "usd"));
        CHECK_FALSE(scenario.exchange_set[0]);
        CHECK(scenario.exchange_set[1]);
        CHECK(scenario.exchange_rates[1].back().value == swr::load_exchange_inv("usd_chf").back().value);
    }

    SUBCASE("chf") {
        REQUIRE(swr::prepare_exchange_rates(scenario, "chf"));
        CHECK(scenario.exchange_set[0]);
        CHECK_FALSE(scenario.exchange_set[1]);
        CHECK(scenario.exchange_rates[0].back().value == swr::load_exchange("usd_chf").back().value);
    }

    // The assets that are already in the right currency are not converted
    const size_t local = scenario.exchange_set[0] ? 1 : 0;
    CHECK(scenario.exchange_rates[local].size() == scenario.values[local].size());
    CHECK(std::ranges::all_of(scenario.exchange_rates[local], [](const auto& v) { return v.value == 1.0f; }));
}

TEST_CASE("utils/cagr_returns") {
    const auto returns = swr::to_cagr_returns(swr::parse_portfolio("us_stocks:60;ch_stocks:40;", false), 10);

    REQUIRE_FALSE(returns.empty());
    CHECK(std::ranges::is_sorted(returns));
    CHECK(swr::to_cagr_returns(swr::parse_portfolio("does_not_exist:100;", false), 10).empty());
}
