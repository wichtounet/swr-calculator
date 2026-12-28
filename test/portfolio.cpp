//=======================================================================
// Copyright Baptiste Wicht 2019-2024.
// Distributed under the MIT License.
// (See accompanying file LICENSE or copy at
//  http://opensource.org/licenses/MIT)
//=======================================================================

#include <sstream>

#include "doctest.h"

#include "portfolio.hpp"

TEST_CASE("portfolio/parse") {
    auto portfolio = swr::parse_portfolio("us_stocks:60;us_bonds:37.5;", false);

    REQUIRE(portfolio.size() == 2);
    CHECK(portfolio[0].asset == "us_stocks");
    CHECK(portfolio[0].allocation == 60.0f);
    CHECK(portfolio[1].asset == "us_bonds");
    CHECK(portfolio[1].allocation == 37.5f);
}

TEST_CASE("portfolio/parse/empty") {
    CHECK(swr::parse_portfolio("", false).empty());

    // Each position must end with a semicolon
    CHECK(swr::parse_portfolio("us_stocks:100", false).empty());
}

TEST_CASE("portfolio/parse/zero") {
    const auto* str = "us_stocks:100;us_bonds:0;";

    CHECK(swr::parse_portfolio(str, false).size() == 1);
    CHECK(swr::parse_portfolio(str, true).size() == 2);
}

TEST_CASE("portfolio/normalize") {
    auto portfolio = swr::parse_portfolio("us_stocks:30;us_bonds:10;", false);
    CHECK(swr::total_allocation(portfolio) == 40.0f);

    swr::normalize_portfolio(portfolio);

    CHECK(portfolio[0].allocation == doctest::Approx(75.0f));
    CHECK(portfolio[1].allocation == doctest::Approx(25.0f));
    CHECK(swr::total_allocation(portfolio) == doctest::Approx(100.0f));
}

TEST_CASE("portfolio/print") {
    std::stringstream ss;
    swr::operator<<(ss, swr::parse_portfolio("us_stocks:60;us_bonds:40;", false));
    CHECK(ss.str() == "{us_stocks:60;us_bonds:40;(2)}");
}
