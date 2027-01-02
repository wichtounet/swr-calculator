//=======================================================================
// Copyright Baptiste Wicht 2019-2024.
// Distributed under the MIT License.
// (See accompanying file LICENSE or copy at
//  http://opensource.org/licenses/MIT)
//=======================================================================

#include <chrono>
#include <cmath>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <httplib.h>

#include "doctest.h"

#include "server.hpp"

// These tests read stock-data, they must run from the root of the repository

namespace {

// Strict JSON validator (RFC 8259), it only checks the syntax
class json_validator {
    std::string_view in;

    bool consume(char c) {
        if (!in.starts_with(c)) {
            return false;
        }

        in.remove_prefix(1);
        return true;
    }

    bool consume(std::string_view literal) {
        if (!in.starts_with(literal)) {
            return false;
        }

        in.remove_prefix(literal.size());
        return true;
    }

    void whitespace() {
        while (consume(' ') || consume('\n') || consume('\r') || consume('\t')) {
        }
    }

    bool digits() {
        size_t n = 0;
        while (n < in.size() && in[n] >= '0' && in[n] <= '9') {
            ++n;
        }

        in.remove_prefix(n);
        return n > 0;
    }

    bool number() {
        consume('-');

        // Leading zeros are not allowed
        if (!consume('0') && !digits()) {
            return false;
        }

        if (consume('.') && !digits()) {
            return false;
        }

        if (consume('e') || consume('E')) {
            if (!consume('+')) {
                consume('-');
            }

            return digits();
        }

        return true;
    }

    bool escape() {
        if (consume('u')) {
            for (size_t i = 0; i < 4; ++i) {
                if (in.empty() || !std::string_view("0123456789abcdefABCDEF").contains(in.front())) {
                    return false;
                }

                in.remove_prefix(1);
            }

            return true;
        }

        if (in.empty() || !std::string_view("\"\\/bfnrt").contains(in.front())) {
            return false;
        }

        in.remove_prefix(1);
        return true;
    }

    bool string() {
        if (!consume('"')) {
            return false;
        }

        while (!in.empty()) {
            if (consume('"')) {
                return true;
            }

            if (consume('\\')) {
                if (!escape()) {
                    return false;
                }
            } else if (static_cast<unsigned char>(in.front()) < 0x20) {
                return false;
            } else {
                in.remove_prefix(1);
            }
        }

        return false;
    }

    bool member() {
        whitespace();
        if (!string()) {
            return false;
        }

        whitespace();
        return consume(':') && value();
    }

    // Parse the elements of an array or object, after the opening character
    template <typename Element>
    bool elements(char close, Element element) {
        whitespace();
        if (consume(close)) {
            return true;
        }

        do {
            if (!element()) {
                return false;
            }
        } while (consume(','));

        return consume(close);
    }

    bool value() {
        whitespace();

        bool valid = false;
        if (consume('{')) {
            valid = elements('}', [this] { return member(); });
        } else if (consume('[')) {
            valid = elements(']', [this] { return value(); });
        } else if (in.starts_with('"')) {
            valid = string();
        } else {
            valid = consume("true") || consume("false") || consume("null") || number();
        }

        whitespace();
        return valid;
    }

public:
    explicit json_validator(std::string_view input) : in(input) {}

    bool validate() {
        return value() && in.empty();
    }
};

bool valid_json(std::string_view input) {
    return json_validator(input).validate();
}

// Run the real API on a free local port
class test_server {
    httplib::Server server;
    int             port;
    std::thread     thread;

public:
    test_server() {
        swr::register_api(server);
        port = server.bind_to_any_port("127.0.0.1");
        REQUIRE(port > 0);
        thread = std::thread([this] { server.listen_after_bind(); });
        server.wait_until_ready();
    }

    ~test_server() {
        server.stop();
        thread.join();
    }

    test_server(const test_server&)            = delete;
    test_server& operator=(const test_server&) = delete;

    // Return the body of the response
    std::string get(const std::string& path, const httplib::Params& params) const {
        httplib::Client client("127.0.0.1", port);
        client.set_read_timeout(60);

        auto res = client.Get(path, params, httplib::Headers{});
        REQUIRE(res);
        CHECK(res->status == 200);
        CHECK(res->get_header_value("Content-Type") == "text/json");
        return res->body;
    }
};

void check_response(const std::string& body, bool error) {
    CAPTURE(body);
    CHECK(valid_json(body));
    CHECK(body.contains(error ? R"("error": true)" : R"("error": false)"));
}

// Replace the value of a parameter
httplib::Params with(httplib::Params params, const std::string& name, const std::string& value) {
    params.erase(name);
    params.emplace(name, value);
    return params;
}

// The value of a numeric field, as written in the response
std::string field(const std::string& body, const std::string& name) {
    const auto key   = "\"" + name + "\": ";
    const auto start = body.find(key);
    REQUIRE(start != std::string::npos);

    const auto value = start + key.size();
    return body.substr(value, body.find_first_of(",\n", value) - value);
}

struct graph_point {
    std::string wr;
    std::string success_rate;
};

// The content of wr_results, in the order of the response, including any duplicate
std::vector<graph_point> parse_graph(const std::string& body) {
    const std::string key   = "\"wr_results\": {";
    const auto        start = body.find(key);
    REQUIRE(start != std::string::npos);

    const auto end = body.find('}', start);
    REQUIRE(end != std::string::npos);

    std::vector<graph_point> graph;

    size_t pos = start + key.size();
    while ((pos = body.find('"', pos)) < end) {
        const auto wr_end = body.find('"', pos + 1);
        const auto wr     = body.substr(pos + 1, wr_end - pos - 1);
        graph.emplace_back(wr, field(body.substr(pos, end - pos), wr));
        pos = wr_end + 1;
    }

    return graph;
}

std::vector<std::string> graph_rates(const std::vector<graph_point>& graph) {
    std::vector<std::string> rates;
    for (const auto& point : graph) {
        rates.push_back(point.wr);
    }
    return rates;
}

const std::vector<std::string> default_rates{"3.00", "3.25", "3.50", "3.75", "4.00", "4.25", "4.50", "4.75", "5.00", "5.25", "5.50", "5.75", "6.00"};

const httplib::Params simple_params{
        {"inflation", "us_inflation"}, {"years", "30"}, {"wr", "4"}, {"start", "1871"}, {"end", "2024"}, {"portfolio", "us_stocks:60;us_bonds:40;"}};

const httplib::Params retirement_params{{"expenses", "50000"}, {"income", "100000"}, {"wr", "4"}, {"sr", "50"}, {"nw", "100000"}};

const httplib::Params fi_planner_params{{"situation", "couple"},
                                        {"birth_year_1", "1988"},
                                        {"birth_year_2", "1990"},
                                        {"life_expectancy", "90"},
                                        {"expenses", "80000"},
                                        {"income_1", "100000"},
                                        {"income_2", "80000"},
                                        {"wr", "3.5"},
                                        {"sr", "40"},
                                        {"nw", "500000"},
                                        {"portfolio", "us_stocks:80;us_bonds:20;"},
                                        {"social_age", "65"},
                                        {"social_amount_1", "1500"},
                                        {"social_amount_2", "1200"},
                                        {"extra_amount", "0"},
                                        {"returns", "50"},
                                        {"second_pillar_1_amount", "100000"},
                                        {"second_pillar_1_age", "65"},
                                        {"second_pillar_1_rate", "1"},
                                        {"second_pillar_2_amount", "50000"},
                                        {"second_pillar_2_age", "65"},
                                        {"second_pillar_2_rate", "1"},
                                        {"third_pillar_1_1_amount", "50000"},
                                        {"third_pillar_1_1_age", "60"},
                                        {"third_pillar_2_1_amount", "20000"},
                                        {"third_pillar_2_1_age", "60"}};

} // namespace

// Make sure that the validator itself can be trusted
TEST_CASE("server/json_validator") {
    for (const auto* json : {"{}", "[]", " { \"a\" : [1, -2.50, 1e+06, 0] , \"b\":{\"c\":true}}\n", R"("\"\u00e9\n")", "null"}) {
        CAPTURE(json);
        CHECK(valid_json(json));
    }

    for (const auto* json :
         {"", "{", "{\"a\": 1,}", "[1,]", "[1 2]", "{\"a\" 1}", "{a: 1}", "{} {}", "nan", "-nan", "inf", "01", "1.", "\"a", "\"\n\"", R"("\x")"}) {
        CAPTURE(json);
        CHECK_FALSE(valid_json(json));
    }
}

TEST_CASE("server/simple/json") {
    const test_server server;

    // The withdrawal rate of the request is integrated in the graph, below, inside, and above its range
    for (const auto* wr : {"0", "2.5", "3", "3.1", "4", "5.75", "5.9", "6", "6.5", "100"}) {
        CAPTURE(wr);
        const auto body = server.get("/api/simple", with(simple_params, "wr", wr));
        check_response(body, false);
        CHECK(body.contains("\"wr_results\""));
    }

    // The number of years is reduced, with a message
    check_response(server.get("/api/simple", with(simple_params, "years", "500")), false);
}

TEST_CASE("server/simple/wr_results/rates") {
    const test_server server;

    // These rates are already in the graph, once rounded to two decimals
    for (const auto* wr : {"3", "4", "5.75", "6", "2.999", "3.001", "4.249", "6.001"}) {
        CAPTURE(wr);
        const auto graph = parse_graph(server.get("/api/simple", with(simple_params, "wr", wr)));
        CHECK(graph_rates(graph) == default_rates);
    }

    // The other rates are added to the graph, in order
    struct extra_rate {
        const char* wr;
        const char* name;
        size_t      position;
    };

    for (const auto& [wr, name, position] : {extra_rate{"0", "0.00", 0},
                                             {"2.5", "2.50", 0},
                                             {"3.1", "3.10", 1},
                                             {"4.6", "4.60", 7},
                                             {"5.9", "5.90", 12},
                                             {"6.5", "6.50", 13},
                                             {"100", "100.00", 13}}) {
        CAPTURE(wr);
        const auto body  = server.get("/api/simple", with(simple_params, "wr", wr));
        const auto graph = parse_graph(body);

        auto expected = default_rates;
        expected.insert(expected.begin() + position, name);
        REQUIRE(graph_rates(graph) == expected);
        CHECK(graph[position].success_rate == field(body, "success_rate"));
    }
}

TEST_CASE("server/simple/wr_results/values") {
    const test_server server;

    for (const auto* rebalance : {"none", "monthly", "yearly", "threshold"}) {
        CAPTURE(rebalance);
        const auto params = with(simple_params, "rebalance", rebalance);
        const auto graph  = parse_graph(server.get("/api/simple", params));
        REQUIRE(graph_rates(graph) == default_rates);

        // Withdrawing more can never be safer
        for (size_t i = 1; i < graph.size(); ++i) {
            CAPTURE(graph[i].wr);
            CHECK(std::stof(graph[i].success_rate) <= std::stof(graph[i - 1].success_rate));
        }

        // The graph must match the result of a complete simulation
        for (const size_t i : {0, 3, 7, 12}) {
            CAPTURE(graph[i].wr);
            CHECK(graph[i].success_rate == field(server.get("/api/simple", with(params, "wr", graph[i].wr)), "success_rate"));
        }

        // Make sure that the comparisons are not between constants
        CHECK(graph.front().success_rate != graph.back().success_rate);
    }
}

TEST_CASE("server/simple/json/error") {
    const test_server server;

    check_response(server.get("/api/simple", {}), true);
    check_response(server.get("/api/simple", with(simple_params, "wr", "nan")), true);
    check_response(server.get("/api/simple", with(simple_params, "inflation", "\"invalid\"")), true);
    check_response(server.get("/api/simple", with(simple_params, "portfolio", "\"invalid\":100;")), true);

    // The error comes from the simulation itself
    check_response(server.get("/api/simple", with(simple_params, "start", "2025")), true);
}

TEST_CASE("server/retirement/json") {
    const test_server server;

    check_response(server.get("/api/retirement", retirement_params), false);
    check_response(server.get("/api/retirement", with(retirement_params, "income", "0")), false);
    check_response(server.get("/api/retirement", {}), true);
    check_response(server.get("/api/retirement", with(retirement_params, "wr", "0")), true);
}

TEST_CASE("server/fi_planner/json") {
    const test_server server;

    check_response(server.get("/api/fi_planner", fi_planner_params), false);
    check_response(server.get("/api/fi_planner", with(fi_planner_params, "situation", "single")), false);
    check_response(server.get("/api/fi_planner", {}), true);
    check_response(server.get("/api/fi_planner", with(fi_planner_params, "situation", "\"invalid\"")), true);
}

namespace {

std::chrono::year_month_day today() {
    return std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now());
}

int current_year() {
    return static_cast<int>(today().year());
}

// The planner starts from the current date, so the tests use ages instead of fixed birth years
std::string born(int age) {
    return std::to_string(current_year() - age);
}

// The default values of the FI planner, for a person of 39 years
const httplib::Params fi_planner_single{{"situation", "single"},
                                        {"birth_year_1", born(39)},
                                        {"birth_year_2", born(39)},
                                        {"life_expectancy", "86"},
                                        {"expenses", "60000"},
                                        {"income_1", "50000"},
                                        {"income_1_rate", "1"},
                                        {"income_2", "50000"},
                                        {"income_2_rate", "1"},
                                        {"wr", "4"},
                                        {"sr", "40"},
                                        {"nw", "100000"},
                                        {"portfolio", "us_stocks:100;"},
                                        {"social_age", "65"},
                                        {"social_amount_1", "1260"},
                                        {"social_amount_2", "1260"},
                                        {"extra_amount", "0"},
                                        {"returns", "50"},
                                        {"second_pillar_1_amount", "10000"},
                                        {"second_pillar_1_age", "65"},
                                        {"second_pillar_1_rate", "1.25"},
                                        {"second_pillar_2_amount", "10000"},
                                        {"second_pillar_2_age", "65"},
                                        {"second_pillar_2_rate", "1.25"},
                                        {"third_pillar_1_1_amount", "10000"},
                                        {"third_pillar_1_1_age", "65"},
                                        {"third_pillar_2_1_amount", "10000"},
                                        {"third_pillar_2_1_age", "65"}};

float planner(const test_server& server, const httplib::Params& params, const std::string& name) {
    const auto body = server.get("/api/fi_planner", params);
    check_response(body, false);
    return std::stof(field(body, name));
}

// The values at the start of each year
std::vector<float> planner_values(const test_server& server, const httplib::Params& params, const std::string& name) {
    const auto body = server.get("/api/fi_planner", params);
    check_response(body, false);

    const std::string key   = "\"" + name + "\": [";
    const auto        start = body.find(key);
    REQUIRE(start != std::string::npos);

    std::stringstream  stream(body.substr(start + key.size()));
    std::vector<float> values;
    for (float value = 0.0f; stream >> value; stream.ignore()) {
        values.push_back(value);
    }
    return values;
}

std::vector<float> planner_net_worth(const test_server& server, const httplib::Params& params) {
    return planner_values(server, params, "net_worth");
}

// The net worth is only a second pillar without interest, so it only changes with its contributions
httplib::Params second_pillar_only(int age) {
    auto params = fi_planner_single;
    for (const auto* name : {"nw", "sr", "third_pillar_1_1_amount", "second_pillar_1_rate", "income_1_rate"}) {
        params = with(params, name, "0");
    }

    params = with(params, "birth_year_1", born(age));
    params = with(params, "income_1", "100000");
    params = with(params, "second_pillar_1_amount", "1");
    return with(params, "expenses", "1000000");
}

} // namespace

TEST_CASE("server/fi_planner/success_rate/net_worth") {
    const test_server server;

    // With the same expenses, more money cannot be worse
    const auto exact = planner(server, with(fi_planner_single, "nw", "1500000"), "success_rate");
    const auto twice = planner(server, with(fi_planner_single, "nw", "3000000"), "success_rate");
    CHECK(twice > exact);
}

TEST_CASE("server/fi_planner/success_rate/couple") {
    const test_server server;

    const auto couple = with(fi_planner_single, "situation", "couple");
    CHECK(planner(server, with(couple, "social_amount_2", "2000"), "success_rate") > planner(server, with(couple, "social_amount_2", "0"), "success_rate"));
}

TEST_CASE("server/fi_planner/shortfall") {
    const test_server server;

    CHECK(planner(server, fi_planner_single, "shortfall_year") == 0);
    CHECK(planner(server, with(fi_planner_single, "second_pillar_1_amount", "1000000"), "shortfall_year") > 0);
}

TEST_CASE("server/fi_planner/fi_ratio") {
    const test_server server;
    CHECK(planner(server, fi_planner_single, "fi_ratio") == doctest::Approx(8.0f));
}

TEST_CASE("server/fi_planner/pillars") {
    const test_server server;

    // All the pillars are part of the net worth
    const auto body = server.get("/api/fi_planner", with(fi_planner_single, "third_pillar_1_1_amount", "200000"));
    CHECK(body.contains(R"("net_worth": [310000)"));
}

TEST_CASE("server/fi_planner/age_gap") {
    const test_server server;

    // The first person is not alive anymore at retirement, the second one dies in 47 years
    const auto params = with(with(fi_planner_single, "situation", "couple"), "birth_year_1", born(80));
    const auto years  = planner(server, params, "retirement_year") - current_year();
    CHECK(years > 6);
    CHECK(planner(server, params, "retirement_years") == 47 - years);
}

TEST_CASE("server/fi_planner/extra_income") {
    const test_server server;

    // An extra income as high as the expenses covers everything, only if both follow inflation
    const auto params = with(with(fi_planner_single, "nw", "1500000"), "social_amount_1", "0");
    CHECK(planner(server, params, "success_rate") < 100.0f);
    CHECK(planner(server, with(params, "extra_amount", "5000"), "success_rate") == 100.0f);

    // In the projection, 13 payments of 1200 are the same as 12 payments of 1300
    const auto extra   = planner_net_worth(server, with(params, "extra_amount", "1300"));
    const auto pension = planner_net_worth(server, with(with(params, "social_age", "0"), "social_amount_1", "1200"));
    REQUIRE(extra.size() == 47);
    REQUIRE(pension.size() == 47);
    CHECK(extra.back() == doctest::Approx(pension.back()).epsilon(0.001));
}

TEST_CASE("server/fi_planner/second_pillar/ages") {
    const test_server server;

    const int  age    = 30;
    const auto values = planner_net_worth(server, second_pillar_only(age));
    REQUIRE(values.size() == 56);

    // Half of the contributions, on the entire income
    auto contribution = [&](int at) { return values.at(at - age + 1) - values.at(at - age); };

    CHECK(contribution(34) == doctest::Approx(3500).epsilon(0.001));
    CHECK(contribution(35) == doctest::Approx(5000).epsilon(0.001));
    CHECK(contribution(44) == doctest::Approx(5000).epsilon(0.001));
    CHECK(contribution(45) == doctest::Approx(7500).epsilon(0.001));
    CHECK(contribution(54) == doctest::Approx(7500).epsilon(0.001));
    CHECK(contribution(55) == doctest::Approx(9000).epsilon(0.001));
}

TEST_CASE("server/fi_planner/savings") {
    const test_server server;

    // Without FI nor withdrawal, to only look at the savings
    auto params = with(with(fi_planner_single, "expenses", "1000000"), "second_pillar_1_amount", "0");
    params      = with(params, "third_pillar_1_1_age", "100");

    // The 3a is invested like the rest, so using it does not change the total savings, below or above its maximum
    for (const auto* sr : {"5", "40"}) {
        CAPTURE(sr);

        const auto with_3a    = planner_net_worth(server, with(with(params, "sr", sr), "third_pillar_1_1_amount", "1"));
        const auto without_3a = planner_net_worth(server, with(with(params, "sr", sr), "third_pillar_1_1_amount", "0"));

        REQUIRE(with_3a.size() == 47);
        REQUIRE(without_3a.size() == 47);
        for (size_t i = 0; i < with_3a.size(); ++i) {
            CHECK(with_3a[i] == doctest::Approx(without_3a[i]).epsilon(0.001));
        }
    }

    // 2500 per year is below the maximum, so everything goes to the 3a and nothing to the portfolio
    const auto savings    = planner_values(server, with(with(params, "sr", "5"), "third_pillar_1_1_amount", "1"), "liquidity");
    const auto no_savings = planner_values(server, with(params, "sr", "0"), "liquidity");
    CHECK(savings.at(10) == doctest::Approx(no_savings.at(10)).epsilon(0.001));
}

TEST_CASE("server/fi_planner/inflation") {
    const test_server server;

    // 750 per month, for a target of 100'000. This is 134 months without inflation.
    auto params = with(second_pillar_only(55), "expenses", "4000");
    params      = with(params, "second_pillar_1_age", "80");

    CHECK(planner(server, params, "fi_number") == doctest::Approx(100000));

    const auto months = 12 * planner(server, params, "years") + planner(server, params, "months");
    CHECK(months >= 148);
    CHECK(months <= 152);
}

TEST_CASE("server/fi_planner/first_year") {
    const test_server server;

    // The income doubles every year, but the current year is not complete
    const auto remaining = 13 - static_cast<unsigned>(today().month());
    const auto values    = planner_net_worth(server, with(second_pillar_only(55), "income_1_rate", "100"));
    REQUIRE(values.size() > 2);

    CHECK(values[1] - values[0] == doctest::Approx(750.0f * remaining).epsilon(0.001));
    CHECK(values[2] - values[1] == doctest::Approx(9000.0f * std::pow(2.0f, remaining / 12.0f)).epsilon(0.001));
}

TEST_CASE("server/fi_planner/alternatives") {
    const test_server server;

    auto alternative = [&](const httplib::Params& params, const std::string& name) {
        const auto body = server.get("/api/fi_planner", params);
        check_response(body, false);
        const auto start = body.find("\"" + name + "\": {");
        REQUIRE(start != std::string::npos);
        return body.substr(start + name.size() + 4);
    };

    auto total_months = [&](const httplib::Params& params) {
        return 12 * planner(server, params, "years") + planner(server, params, "months");
    };

    // The alternatives must be the same as complete requests with these values
    for (const auto* situation : {"single", "couple"}) {
        CAPTURE(situation);

        const auto params  = with(fi_planner_single, "situation", situation);
        const auto savings = alternative(params, "more_savings");
        const auto less    = alternative(params, "less_expenses");

        CHECK(field(savings, "sr") == "45.00");
        CHECK(field(less, "expenses") == "55000.00");

        CHECK(std::stof(field(savings, "total_months")) == total_months(with(params, "sr", "45")));
        CHECK(std::stof(field(less, "total_months")) == total_months(with(params, "expenses", "55000")));
        CHECK(std::stof(field(savings, "total_months")) < total_months(params));
        CHECK(std::stof(field(less, "total_months")) < total_months(params));

        const auto pessimistic = alternative(params, "pessimistic");
        const auto optimistic  = alternative(params, "optimistic");

        CHECK(std::stof(field(pessimistic, "returns")) == planner(server, with(params, "returns", "30"), "returns"));
        CHECK(std::stof(field(optimistic, "returns")) == planner(server, with(params, "returns", "70"), "returns"));

        CHECK(std::stof(field(pessimistic, "total_months")) == total_months(with(params, "returns", "30")));
        CHECK(std::stof(field(optimistic, "total_months")) == total_months(with(params, "returns", "70")));
        CHECK(std::stof(field(pessimistic, "total_months")) > total_months(params));
        CHECK(std::stof(field(optimistic, "total_months")) < total_months(params));
    }

    // The values stay valid
    CHECK(field(alternative(with(fi_planner_single, "sr", "98"), "more_savings"), "sr") == "100.00");
    CHECK(field(alternative(with(fi_planner_single, "expenses", "4000"), "less_expenses"), "expenses") == "4000.00");
}

TEST_CASE("server/fi_planner/never_fi") {
    const test_server server;

    auto params = with(with(fi_planner_single, "income_1", "0"), "nw", "10000");
    params      = with(with(params, "second_pillar_1_amount", "0"), "third_pillar_1_1_amount", "0");

    const auto body = server.get("/api/fi_planner", params);
    check_response(body, false);
    CHECK(body.contains(R"("fi_reached": false)"));
    CHECK(field(body, "success_rate") == "0.00");
}

TEST_CASE("server/fi_planner/no_expenses") {
    const test_server server;
    check_response(server.get("/api/fi_planner", with(fi_planner_single, "expenses", "")), true);
}
