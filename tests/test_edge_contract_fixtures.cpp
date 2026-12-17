/**
 * What BaseEdgeNode's publish_* helpers and the camera streamer's edge_health
 * heartbeat put on the wire, checked against the golden fixtures in
 * common/protobuf/fixtures/mqtt/ (see mqtt_contract_fixtures.h): the same
 * topic, field names and JSON value types. No broker: the node publishes
 * through an IMqttClient that records each message.
 *
 * The MQTT client's own helpers are checked in test_mqtt_contract_fixtures.cpp.
 */

#include "cyberwave/camera_streaming.h"
#include "cyberwave/client.h"
#include "cyberwave/edge/base_edge_node.h"
#include "cyberwave/edge/edge_config.h"

#include "mqtt_contract_fixtures.h"

#include <array>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace cyberwave;

namespace
{

using contract::expect_matches;
using contract::json;
using contract::kFixtureTwin;
using contract::known_divergence;
using contract::Rules;

const std::string kTwin = kFixtureTwin;

struct RecordingMqtt : IMqttClient
{
    std::string source_type = SOURCE_TYPE_EDGE;

    bool is_connected() const override { return true; }
    std::string get_topic_prefix() const override { return ""; }
    std::string default_source_type() const override { return source_type; }
    void update_joint_state(const std::string&, const std::string&, double) override {}
    void publish(const std::string& topic, const std::string& json_payload) override
    {
        std::lock_guard<std::mutex> lock(mutex);
        published.emplace_back(topic, json_payload);
    }
    void subscribe(const std::string&, MqttMessageHandler) override {}

    /** Every message published so far, then forgets them. */
    std::vector<std::pair<std::string, std::string>> take()
    {
        std::lock_guard<std::mutex> lock(mutex);
        return std::exchange(published, {});
    }

    /** The one message published since the last take(). */
    std::pair<std::string, std::string> take_one(const std::string& what)
    {
        auto messages = take();
        if (messages.size() != 1)
            contract::fail(what + ": published " + std::to_string(messages.size()) + " messages, expected 1");
        return messages.front();
    }

    std::mutex mutex;
    std::vector<std::pair<std::string, std::string>> published;
};

struct ContractNode : BaseEdgeNode
{
    ContractNode(const EdgeNodeConfig& config, Client& client) : BaseEdgeNode(config, client) {}
    void setup() override {}
    void subscribe_to_commands() override {}
    void cleanup() override {}
    void main_loop() override { request_shutdown(); }
    HealthStatus build_health_status() override { return {}; }
};

EdgeNodeConfig node_config(const std::string& source_type)
{
    EdgeNodeConfig config;
    config.cyberwave_api_key = "contract-fixture-key";
    config.cyberwave_base_url = "https://example.invalid";
    config.edge_uuid = "macbook-pro-a1b2c3d4e5f6";
    config.twin_uuid = kTwin;
    config.source_type = source_type;
    config.validate();
    return config;
}

/** A node publishing through `mqtt`, stamping `source_type`. */
struct Harness
{
    explicit Harness(const std::string& source_type)
        : config(node_config(source_type)), client(config.to_sdk_config()), mqtt(std::make_shared<RecordingMqtt>()),
          node(config, client)
    {
        // The node asks the client for its MQTT client at each publish.
        client.set_mqtt_client(mqtt);
    }
    EdgeNodeConfig config;
    Client client;
    std::shared_ptr<RecordingMqtt> mqtt;
    ContractNode node;
};

// --- BaseEdgeNode ------------------------------------------------------------

void test_position_and_rotation()
{
    Harness h(SOURCE_TYPE_SIM);

    h.node.publish_position(kTwin, 1.25, -0.5, 0.125);
    auto [topic, payload] = h.mqtt->take_one("publish_position");
    expect_matches("BaseEdgeNode::publish_position", "twin/v1/position.json", topic, payload);

    // DIVERGENCE: BaseEdgeNode builds its payloads with cpprest's web::json,
    // which writes a double holding a whole number as an integer: z = 0.0 goes
    // out as `"z":0`. position.json declares `"z": 0.0` (TwinPositionPayload's
    // Vec3 is double), and the recording pipeline infers int64 from `0` and
    // float64 from `0.0`. The MQTT client's helpers write `0.0` (checked in
    // test_mqtt_contract_fixtures.cpp), as Python does.
    h.node.publish_position(kTwin, 1.25, -0.5, 0.0, std::array<double, 4>{0.0, 0.0, 0.04998, 0.99875});
    auto messages = h.mqtt->take();
    if (messages.size() != 2)
        contract::fail("publish_position with a rotation published " + std::to_string(messages.size()) +
                       " messages, expected position then rotation");
    known_divergence("BaseEdgeNode::publish_position (whole-number coordinate)", "twin/v1/position.json",
                     messages[0].first, messages[0].second, {"position.z: sent integer, fixture has float"});
    // The same for the quaternion: rotation.json declares x = 0.0 and y = 0.0.
    known_divergence("BaseEdgeNode::publish_position (rotation, whole-number components)", "twin/v1/rotation.json",
                     messages[1].first, messages[1].second,
                     {"rotation.x: sent integer, fixture has float", "rotation.y: sent integer, fixture has float"});

    h.node.publish_position(kTwin, 1.25, -0.5, 0.125, std::array<double, 4>{0.0125, -0.25, 0.04998, 0.99875});
    messages = h.mqtt->take();
    if (messages.size() != 2)
        contract::fail("publish_position with a rotation published " + std::to_string(messages.size()) + " messages");
    expect_matches("BaseEdgeNode::publish_position (rotation)", "twin/v1/rotation.json", messages[1].first,
                   messages[1].second);
}

void test_joint_states()
{
    Harness h(SOURCE_TYPE_EDGE);
    h.node.publish_joint_states(kTwin, {{"shoulder_pan_joint", 1.57}, {"elbow_joint", -0.4}});
    auto [topic, payload] = h.mqtt->take_one("publish_joint_states");
    expect_matches("BaseEdgeNode::publish_joint_states", "twin/v1/joint_states.json", topic, payload,
                   Rules{{"joint_states"}, {}});
}

void test_nav_status()
{
    // NavigationStatusPayload declares `string message = 18`, which
    // status.json leaves out (the sim does not send it; an edge node may).
    const json declared_message = {{"message", ""}};

    Harness h(SOURCE_TYPE_SIM);
    h.node.publish_nav_status(kTwin, "d0b0e8a7-7d6e-4e73-bf2d-9c420ff14c75", "running", std::string("on the way"),
                              42.5);
    auto [topic, payload] = h.mqtt->take_one("publish_nav_status");
    expect_matches("BaseEdgeNode::publish_nav_status", "twin/navigate/v1/status.json", topic, payload, {},
                   declared_message);

    // DIVERGENCE: the cpprest whole-number spelling again. progress = 40.0
    // goes out as `"progress":40`; status.json declares `"progress": 40.0`
    // (NavigationStatusPayload.progress is double).
    h.node.publish_nav_status(kTwin, "d0b0e8a7-7d6e-4e73-bf2d-9c420ff14c75", "running", std::nullopt, 40.0);
    std::tie(topic, payload) = h.mqtt->take_one("publish_nav_status (whole-number progress)");
    known_divergence("BaseEdgeNode::publish_nav_status (whole-number progress)", "twin/navigate/v1/status.json", topic,
                     payload, {"progress: sent integer, fixture has float"}, {}, declared_message);
}

void test_health()
{
    // edge_health is open by design: a node's build_health_status() adds its
    // own keys, which the contract does not declare.
    const Rules open_top_level{{}, {""}};

    Harness h(SOURCE_TYPE_EDGE);
    h.node.publish_health(kTwin, {{"status", "ok"}, {"driver", "contract-test"}});
    auto [topic, payload] = h.mqtt->take_one("publish_health");
    expect_matches("BaseEdgeNode::publish_health", "twin/v1/edge_health.json", topic, payload, open_top_level);

    // DIVERGENCE: HealthStatus is map<string, string>, so every key a node
    // adds goes out as a JSON string, the keys edge_health declares as numbers
    // included: host_cpu_percent = "23.5" where edge_health.json has 23.5
    // (TwinEdgeHealthPayload.host_cpu_percent is double), stream_count = "1"
    // where it has 1 (int32).
    h.node.publish_health(kTwin, {{"host_cpu_percent", "23.5"}, {"stream_count", "1"}});
    std::tie(topic, payload) = h.mqtt->take_one("publish_health (declared numeric keys)");
    known_divergence(
        "BaseEdgeNode::publish_health (declared numeric keys)", "twin/v1/edge_health.json", topic, payload,
        {"host_cpu_percent: sent string, fixture has float", "stream_count: sent string, fixture has integer"},
        open_top_level);
}

void test_gps()
{
    Harness h(SOURCE_TYPE_EDGE);
    GpsFix fix;
    fix.latitude = 45.4642;
    fix.longitude = 9.19;
    fix.altitude = 132.5;
    fix.satellite_count = 14;
    fix.signal_level = 5;
    fix.compass_heading = 87.5;
    fix.horizontal_accuracy = 0.8;
    fix.vertical_accuracy = 1.4;
    fix.fix_type = "3d";
    h.node.publish_gps(kTwin, fix);
    auto [topic, payload] = h.mqtt->take_one("publish_gps");
    expect_matches("BaseEdgeNode::publish_gps", "twin/v1/gps.json", topic, payload);
}

// --- Camera streamer heartbeat -------------------------------------------------

void test_camera_edge_health()
{
    auto mqtt = std::make_shared<RecordingMqtt>();
    mqtt->source_type = SOURCE_TYPE_EDGE;
    EncodedH264CameraStreamer streamer(mqtt, kTwin);
    streamer.set_log_callback([](const std::string&) {});
    streamer.start();
    if (!streamer.running())
    {
        std::printf("SKIP  EncodedH264CameraStreamer edge_health: no WebRTC adapter in this build\n");
        return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    streamer.stop();

    std::optional<std::pair<std::string, std::string>> heartbeat;
    for (const auto& message : mqtt->take())
    {
        if (message.first.size() >= 12 && message.first.compare(message.first.size() - 12, 12, "/edge_health") == 0)
            heartbeat = message;
    }
    if (!heartbeat)
        contract::fail("EncodedH264CameraStreamer published no edge_health heartbeat in 200 ms");
    // streams is map<string, StreamHealth>, keyed by stream id.
    expect_matches("EncodedH264CameraStreamer edge_health", "twin/v1/edge_health.json", heartbeat->first,
                   heartbeat->second, Rules{{"streams"}, {}});
}

} // namespace

int main()
{
    // The fixture topics carry no prefix; keep the developer's environment out.
    unsetenv("CYBERWAVE_MQTT_TOPIC_PREFIX");
    unsetenv("CYBERWAVE_ENVIRONMENT");
    unsetenv("ENVIRONMENT");

    test_position_and_rotation();
    test_joint_states();
    test_nav_status();
    test_health();
    test_gps();
    test_camera_edge_health();
    std::printf("test_edge_contract_fixtures: all checks passed\n");
    return 0;
}
