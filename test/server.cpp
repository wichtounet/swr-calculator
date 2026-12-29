//=======================================================================
// Copyright Baptiste Wicht 2019-2024.
// Distributed under the MIT License.
// (See accompanying file LICENSE or copy at
//  http://opensource.org/licenses/MIT)
//=======================================================================

#include <string>
#include <string_view>
#include <thread>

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
