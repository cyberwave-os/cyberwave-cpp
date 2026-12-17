/**
 * Checks a message the C++ SDK publishes against the golden MQTT fixtures in
 * common/protobuf/fixtures/mqtt/, the same files the backend's
 * test_telemetry_contract_fixtures.py checks its parsers against.
 *
 * A fixture's `payload` lists the fields its topic's contract declares (most
 * fixtures list every declared field, more than one publisher sends), so a
 * published message passes when:
 *
 *   - its topic is the fixture's `topic` (published with no topic prefix, and
 *     the fixture's twin UUID);
 *   - every field it sends is a field of the fixture's payload, recursively;
 *   - every field it sends has the fixture field's JSON type, where an integer
 *     and a float are different types (the recording pipeline infers int64 from
 *     `5` and float64 from `5.0`).
 *
 * A field the publisher leaves out is not a difference. Neither is a `null`:
 * proto3 JSON reads `null` as "unset", and the Python SDK sends it the same way
 * (edge_health's deprecated `camera_config`).
 *
 * The fixtures are found through the CYBERWAVE_MQTT_FIXTURES_DIR compile
 * definition, which the build points at the monorepo's common/ tree.
 */

#ifndef CYBERWAVE_TESTS_MQTT_CONTRACT_FIXTURES_H
#define CYBERWAVE_TESTS_MQTT_CONTRACT_FIXTURES_H

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#ifndef CYBERWAVE_MQTT_FIXTURES_DIR
#error "CYBERWAVE_MQTT_FIXTURES_DIR must name common/protobuf/fixtures/mqtt"
#endif

namespace contract
{

using json = nlohmann::json;

/** The twin every fixture topic names. */
inline constexpr const char* kFixtureTwin = "8f1c2d3e-0000-4000-8000-000000000001";

[[noreturn]] inline void fail(const std::string& message)
{
    std::fprintf(stderr, "FAIL: %s\n", message.c_str());
    std::exit(1);
}

struct Fixture
{
    std::string topic;
    json payload;
};

/** Load `<fixtures>/mqtt/<relative>`, e.g. "twin/v1/position.json". */
inline Fixture load(const std::string& relative)
{
    const std::string path = std::string(CYBERWAVE_MQTT_FIXTURES_DIR) + "/" + relative;
    std::ifstream in(path);
    if (!in)
        fail("cannot open fixture " + path);
    json document;
    try
    {
        document = json::parse(in);
    }
    catch (const json::exception& e)
    {
        fail("fixture " + path + " is not JSON: " + e.what());
    }
    if (!document.contains("topic") || !document["topic"].is_string() || !document.contains("payload") ||
        !document["payload"].is_object())
    {
        fail("fixture " + path + " has no string `topic` or object `payload`");
    }
    return {document["topic"].get<std::string>(), document["payload"]};
}

/** The JSON type of a value, telling an integer from a float. */
inline std::string kind(const json& value)
{
    switch (value.type())
    {
        case json::value_t::null:
            return "null";
        case json::value_t::boolean:
            return "boolean";
        case json::value_t::number_integer:
        case json::value_t::number_unsigned:
            return "integer";
        case json::value_t::number_float:
            return "float";
        case json::value_t::string:
            return "string";
        case json::value_t::object:
            return "object";
        case json::value_t::array:
            return "array";
        default:
            return "other";
    }
}

/**
 * How to read a fixture beyond "these are the fields".
 *
 * `maps`: dotted paths of map fields (`map<string, T>` in the contract), whose
 * keys are names the caller picks (joint names, stream ids). Each value sent
 * is checked against the type of the fixture map's values.
 *
 * `open`: dotted paths ("" for the top level) of objects that accept keys the
 * contract does not declare, such as edge_health, whose contract is open by
 * design. A declared key there must still have its declared type.
 */
struct Rules
{
    std::set<std::string> maps;
    std::set<std::string> open;
};

namespace detail
{

inline std::string join(const std::string& path, const std::string& key)
{
    return path.empty() ? key : path + "." + key;
}

inline void compare(const json& sent, const json& declared, const std::string& path, const Rules& rules,
                    std::vector<std::string>& out)
{
    if (sent.is_null())
        return; // proto3 JSON: null is unset.
    const std::string sent_kind = kind(sent);
    const std::string declared_kind = kind(declared);
    if (sent_kind != declared_kind)
    {
        out.push_back((path.empty() ? std::string("payload") : path) + ": sent " + sent_kind + ", fixture has " +
                      declared_kind);
        return;
    }
    if (sent.is_array())
    {
        if (declared.empty())
            return;
        for (std::size_t i = 0; i < sent.size(); ++i)
            compare(sent[i], declared[0], path + "[" + std::to_string(i) + "]", rules, out);
        return;
    }
    if (!sent.is_object())
        return;

    if (rules.maps.count(path) != 0)
    {
        if (declared.empty())
            fail("fixture map " + path + " has no value to take the type from");
        const json& value_type = declared.begin().value();
        for (const auto& [name, value] : sent.items())
            compare(value, value_type, join(path, name), rules, out);
        return;
    }
    const bool open = rules.open.count(path) != 0;
    for (const auto& [key, value] : sent.items())
    {
        const auto declared_field = declared.find(key);
        if (declared_field == declared.end())
        {
            if (!open)
                out.push_back(join(path, key) + ": sent, not in the fixture");
            continue;
        }
        compare(value, *declared_field, join(path, key), rules, out);
    }
}

inline std::string describe(const std::vector<std::string>& items)
{
    std::string text;
    for (const auto& item : items)
        text += "\n    " + item;
    return text.empty() ? "\n    (none)" : text;
}

} // namespace detail

/**
 * Every way a published message departs from a fixture, sorted.
 *
 * `declared_elsewhere` is merged into the fixture's payload first (JSON merge
 * patch) for fields the topic's .proto declares but its fixture leaves out on
 * purpose; the caller names the .proto field it stands for.
 */
inline std::vector<std::string> differences(const std::string& fixture_file, const std::string& topic,
                                            const std::string& payload, const Rules& rules = {},
                                            const json& declared_elsewhere = json::object())
{
    Fixture fixture = load(fixture_file);
    fixture.payload.merge_patch(declared_elsewhere);

    std::vector<std::string> out;
    if (topic != fixture.topic)
        out.push_back("topic: sent " + topic + ", fixture has " + fixture.topic);

    json sent;
    try
    {
        sent = json::parse(payload);
    }
    catch (const json::exception& e)
    {
        fail("published payload on " + topic + " is not JSON (" + e.what() + "): " + payload);
    }
    detail::compare(sent, fixture.payload, "", rules, out);
    std::sort(out.begin(), out.end());
    return out;
}

/** Fail unless `payload` on `topic` matches `fixture_file`. */
inline void expect_matches(const std::string& what, const std::string& fixture_file, const std::string& topic,
                           const std::string& payload, const Rules& rules = {},
                           const json& declared_elsewhere = json::object())
{
    const auto found = differences(fixture_file, topic, payload, rules, declared_elsewhere);
    if (!found.empty())
        fail(what + " departs from " + fixture_file + ":" + detail::describe(found) + "\n  payload: " + payload);
    std::printf("ok    %s matches %s\n", what.c_str(), fixture_file.c_str());
}

/**
 * A known divergence between the SDK and a fixture: the contract check for
 * this publisher is disabled, and the difference it would report is pinned.
 *
 * Passes, and says the check is disabled, while the differences are exactly
 * `documented`. Fails when they change, so a fix (or a new divergence) cannot
 * go unnoticed: once the SDK matches, replace the call with expect_matches().
 */
inline void known_divergence(const std::string& what, const std::string& fixture_file, const std::string& topic,
                             const std::string& payload, std::vector<std::string> documented, const Rules& rules = {},
                             const json& declared_elsewhere = json::object())
{
    const auto found = differences(fixture_file, topic, payload, rules, declared_elsewhere);
    std::sort(documented.begin(), documented.end());
    if (found != documented)
    {
        fail(what + " no longer departs from " + fixture_file +
             " as documented.\n  documented:" + detail::describe(documented) + "\n  now:" + detail::describe(found) +
             "\n  If the SDK now matches the fixture, turn this check into expect_matches().\n  payload: " + payload);
    }
    std::printf("SKIP  %s vs %s: contract check disabled, known divergence:%s\n", what.c_str(), fixture_file.c_str(),
                detail::describe(found).c_str());
}

} // namespace contract

#endif // CYBERWAVE_TESTS_MQTT_CONTRACT_FIXTURES_H
