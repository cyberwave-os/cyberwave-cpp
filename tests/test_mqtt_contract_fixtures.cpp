/**
 * What the C++ SDK's MQTT client puts on the wire, checked against the golden
 * fixtures in common/protobuf/fixtures/mqtt/ (see mqtt_contract_fixtures.h for
 * what "matches" means): the same topic, field names and JSON value types.
 *
 * Two publishers are covered here, both without a broker:
 *
 *   - CyberwaveMQTTClient (mqtt/mqtt_client.cpp, compiled into this test),
 *     whose libmosquitto calls land in the fake below: connect_async()
 *     reports a successful CONNACK at once and publish() records the message.
 *     So the bytes checked are the bytes the client would hand to libmosquitto,
 *     session_id stamp included.
 *   - IMqttClient's default helpers (include/cyberwave/mqtt_interface.h),
 *     through a subclass that records publish().
 *
 * BaseEdgeNode and the camera streamer's heartbeat are checked in
 * test_edge_contract_fixtures.cpp, which needs the whole SDK.
 *
 * Fixtures with no C++ publisher, so not checked: twin/v1/metrics, twin/v1/imu,
 * twin/v1/frame_poses, twin/metrics/v1/channel and environment/object/v1/pose.
 */

#include "mqtt_client.h"

#include "mqtt_contract_fixtures.h"

#include <mosquitto.h>

#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace cyberwave;

// --- Fake libmosquitto -------------------------------------------------------
//
// Every libmosquitto function mqtt_client.cpp calls, so this test links no
// libmosquitto. Signatures come from <mosquitto.h>, so a drift fails to compile.

struct mosquitto
{
    void* obj = nullptr;
    void (*on_connect)(struct mosquitto*, void*, int) = nullptr;
};

namespace
{
std::vector<std::pair<std::string, std::string>> g_published;
}

extern "C"
{
    int mosquitto_lib_init(void) { return MOSQ_ERR_SUCCESS; }
    int mosquitto_lib_cleanup(void) { return MOSQ_ERR_SUCCESS; }
    struct mosquitto* mosquitto_new(const char*, bool, void* obj)
    {
        auto* mosq = new mosquitto();
        mosq->obj = obj;
        return mosq;
    }
    void mosquitto_destroy(struct mosquitto* mosq) { delete mosq; }
    void mosquitto_connect_callback_set(struct mosquitto* mosq, void (*on_connect)(struct mosquitto*, void*, int))
    {
        mosq->on_connect = on_connect;
    }
    void mosquitto_disconnect_callback_set(struct mosquitto*, void (*)(struct mosquitto*, void*, int)) {}
    void mosquitto_message_callback_set(struct mosquitto*,
                                        void (*)(struct mosquitto*, void*, const struct mosquitto_message*))
    {
    }
    int mosquitto_username_pw_set(struct mosquitto*, const char*, const char*) { return MOSQ_ERR_SUCCESS; }
    int mosquitto_reconnect_delay_set(struct mosquitto*, unsigned int, unsigned int, bool) { return MOSQ_ERR_SUCCESS; }
    int mosquitto_int_option(struct mosquitto*, enum mosq_opt_t, int) { return MOSQ_ERR_SUCCESS; }
    int mosquitto_tls_set(struct mosquitto*, const char*, const char*, const char*, const char*,
                          int (*)(char*, int, int, void*))
    {
        return MOSQ_ERR_SUCCESS;
    }
    int mosquitto_tls_insecure_set(struct mosquitto*, bool) { return MOSQ_ERR_SUCCESS; }
    int mosquitto_loop_start(struct mosquitto*) { return MOSQ_ERR_SUCCESS; }
    int mosquitto_loop_stop(struct mosquitto*, bool) { return MOSQ_ERR_SUCCESS; }
    int mosquitto_connect_async(struct mosquitto* mosq, const char*, int, int)
    {
        // The broker accepted: what the network thread would report.
        if (mosq->on_connect)
            mosq->on_connect(mosq, mosq->obj, 0);
        return MOSQ_ERR_SUCCESS;
    }
    int mosquitto_disconnect(struct mosquitto*) { return MOSQ_ERR_SUCCESS; }
    int mosquitto_publish(struct mosquitto*, int*, const char* topic, int payloadlen, const void* payload, int, bool)
    {
        g_published.emplace_back(topic, std::string(static_cast<const char*>(payload), payloadlen));
        return MOSQ_ERR_SUCCESS;
    }
    int mosquitto_subscribe(struct mosquitto*, int*, const char*, int) { return MOSQ_ERR_SUCCESS; }
    int mosquitto_unsubscribe(struct mosquitto*, int*, const char*) { return MOSQ_ERR_SUCCESS; }
    const char* mosquitto_strerror(int) { return "fake libmosquitto error"; }
    const char* mosquitto_connack_string(int) { return "fake libmosquitto connack"; }
}

namespace
{

using contract::expect_matches;
using contract::json;
using contract::kFixtureTwin;
using contract::known_divergence;
using contract::Rules;

const std::string kTwin = kFixtureTwin;
constexpr double kTimestamp = 1788433200.25;

void check(bool ok, const char* what)
{
    if (!ok)
        contract::fail(what);
}

// The map fields of JointAggregatedPayload (mqtt/joint/v1/update.proto).
const Rules kJointMaps{{"positions", "velocities", "accelerations", "efforts", "target_positions", "target_velocities",
                        "target_accelerations", "target_efforts", "camera_frame_counters", "applied_position_targets"},
                       {}};

// JointAggregatedPayload declares target_positions / target_velocities /
// target_accelerations / target_efforts (fields 20-23), map<string, double>
// like the measured channels; update.json leaves them out on purpose (they
// replace the measured maps on a command). Typed as the measured maps.
json declared_targets()
{
    const json measured = contract::load("joint/v1/update.json").payload;
    return {{"target_positions", measured["positions"]},
            {"target_velocities", measured["velocities"]},
            {"target_accelerations", measured["accelerations"]},
            {"target_efforts", measured["efforts"]}};
}

/** The last message published since the previous call. */
std::pair<std::string, std::string> last_published(std::vector<std::pair<std::string, std::string>>& log,
                                                   const char* what)
{
    if (log.empty())
        contract::fail(std::string(what) + ": nothing was published");
    auto message = log.back();
    log.clear();
    return message;
}

// --- CyberwaveMQTTClient ------------------------------------------------------

std::unique_ptr<CyberwaveMQTTClient> connected_client(const std::string& source_type)
{
    CyberwaveConfig config;
    config.mqtt_host = "broker.invalid";
    config.mqtt_port = 1883;
    config.mqtt_api_token = "contract-fixture-token";
    config.source_type = source_type;
    auto client = std::make_unique<CyberwaveMQTTClient>(config);
    client->connect();
    check(client->is_connected(), "the fake broker accepted the connection");
    check(client->get_topic_prefix().empty(), "no topic prefix, as the fixture topics have none");
    g_published.clear();
    return client;
}

void test_real_client_pose()
{
    auto client = connected_client(SOURCE_TYPE_SIM);

    client->update_twin_position(kTwin, Position{1.25, -0.5, 0.0});
    auto [topic, payload] = last_published(g_published, "update_twin_position");
    expect_matches("CyberwaveMQTTClient::update_twin_position", "twin/v1/position.json", topic, payload);

    Rotation rotation;
    rotation.w = 0.99875;
    rotation.x = 0.0;
    rotation.y = 0.0;
    rotation.z = 0.04998;
    client->update_twin_rotation(kTwin, rotation);
    std::tie(topic, payload) = last_published(g_published, "update_twin_rotation");
    expect_matches("CyberwaveMQTTClient::update_twin_rotation", "twin/v1/rotation.json", topic, payload);

    client->update_twin_scale(kTwin, Scale{1.0, 1.0, 2.0});
    std::tie(topic, payload) = last_published(g_published, "update_twin_scale");
    expect_matches("CyberwaveMQTTClient::update_twin_scale", "twin/v1/scale.json", topic, payload);
}

void test_real_client_gps()
{
    auto client = connected_client(SOURCE_TYPE_EDGE);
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
    client->update_twin_gps(kTwin, fix);
    auto [topic, payload] = last_published(g_published, "update_twin_gps");
    expect_matches("CyberwaveMQTTClient::update_twin_gps", "twin/v1/gps.json", topic, payload);
}

void test_real_client_single_joint()
{
    auto client = connected_client(SOURCE_TYPE_EDGE);

    JointState state;
    state.position = 1.57;
    state.velocity = 0.1;
    client->update_joint_state(kTwin, "shoulder_pan_joint", state, kTimestamp);
    auto [topic, payload] = last_published(g_published, "update_joint_state");
    expect_matches("CyberwaveMQTTClient::update_joint_state", "joint/v1/update_single.json", topic, payload);

    // Every channel. JointStatePayload.joint_state is a JointState, which
    // declares acceleration (field 3) and effort (field 4) as optional double;
    // update_single.json shows only position and velocity.
    state.acceleration = 0.0;
    state.effort = 2.5;
    client->update_joint_state(kTwin, "shoulder_pan_joint", state, kTimestamp);
    std::tie(topic, payload) = last_published(g_published, "update_joint_state (every channel)");
    expect_matches("CyberwaveMQTTClient::update_joint_state (every channel)", "joint/v1/update_single.json", topic,
                   payload, {}, {{"joint_state", {{"acceleration", 0.0}, {"effort", 0.0}}}});
}

void test_real_client_aggregated_joints()
{
    auto client = connected_client(SOURCE_TYPE_EDGE_FOLLOWER);

    client->update_joints_state(kTwin, {{"_1", 0.5}, {"_2", 0.3}}, SOURCE_TYPE_EDGE_FOLLOWER,
                                {{"_1", 0.0}, {"_2", 0.01}}, {{"_1", 1.2}, {"_2", 0.8}}, kTimestamp,
                                "c25a1938-16fa-47e7-b941-5792d375bd3d", "", "openvla", {{"_1", 0.0}, {"_2", 0.0}});
    auto [topic, payload] = last_published(g_published, "update_joints_state");
    expect_matches("CyberwaveMQTTClient::update_joints_state (aggregated)", "joint/v1/update.json", topic, payload,
                   kJointMaps);

    // DIVERGENCE: with positions alone, update_joints_state() sends the flat
    // legacy shape, joint names as top-level keys:
    //   {"source_type":"edge_follower","_1":0.5,"_2":0.3,"session_id":"sdk_..."}
    // update.json (JointAggregatedPayload) has `positions: {"_1": 0.5, ...}`
    // instead, and joint/v1/update.proto says the flat shape is not covered by
    // the contract. The Python SDK's update_joints_state moves positions alone
    // under `positions` when it stamps the update with `source_timestamp_ns`
    // and `clock_id`, so it sends the flat shape only where it can't name its
    // clock. This SDK sends no source stamp, so the fixture's stamp keys
    // (source_timestamp_ns, clock_id, clock_epoch_offset_ns, rig_clock) are
    // never sent here.
    client->update_joints_state(kTwin, {{"_1", 0.5}, {"_2", 0.3}}, SOURCE_TYPE_EDGE_FOLLOWER);
    std::tie(topic, payload) = last_published(g_published, "update_joints_state (positions only)");
    known_divergence("CyberwaveMQTTClient::update_joints_state (positions only, flat)", "joint/v1/update.json", topic,
                     payload, {"_1: sent, not in the fixture", "_2: sent, not in the fixture"}, kJointMaps);

    client->update_joint_targets(kTwin, {{"_1", 0.5}, {"_2", 0.31}}, SOURCE_TYPE_EDGE_FOLLOWER,
                                 {{"_1", 0.0}, {"_2", 0.01}}, {{"_1", 1.2}, {"_2", 0.8}}, kTimestamp,
                                 "c25a1938-16fa-47e7-b941-5792d375bd3d", "", "openvla", {{"_1", 0.0}, {"_2", 0.0}});
    std::tie(topic, payload) = last_published(g_published, "update_joint_targets");
    expect_matches("CyberwaveMQTTClient::update_joint_targets", "joint/v1/update.json", topic, payload, kJointMaps,
                   declared_targets());
}

// --- IMqttClient default helpers ---------------------------------------------

struct RecordingClient : IMqttClient
{
    std::string source_type = SOURCE_TYPE_EDGE;
    std::vector<std::pair<std::string, std::string>> published;

    bool is_connected() const override { return true; }
    std::string get_topic_prefix() const override { return ""; }
    std::string default_source_type() const override { return source_type; }
    void update_joint_state(const std::string&, const std::string&, double) override {}
    void publish(const std::string& topic, const std::string& json_payload) override
    {
        published.emplace_back(topic, json_payload);
    }
    void subscribe(const std::string&, MqttMessageHandler) override {}
};

void test_default_helpers_pose()
{
    RecordingClient client;
    client.source_type = SOURCE_TYPE_SIM;
    IMqttClient& mqtt = client;

    mqtt.update_twin_position(kTwin, 1.25, -0.5, 0.0);
    auto [topic, payload] = last_published(client.published, "IMqttClient::update_twin_position");
    expect_matches("IMqttClient::update_twin_position (default)", "twin/v1/position.json", topic, payload);

    mqtt.update_twin_rotation(kTwin, 0.99875, 0.0, 0.0, 0.04998);
    std::tie(topic, payload) = last_published(client.published, "IMqttClient::update_twin_rotation");
    expect_matches("IMqttClient::update_twin_rotation (default)", "twin/v1/rotation.json", topic, payload);

    mqtt.update_twin_scale(kTwin, 1.0, 1.0, 2.0);
    std::tie(topic, payload) = last_published(client.published, "IMqttClient::update_twin_scale");
    expect_matches("IMqttClient::update_twin_scale (default)", "twin/v1/scale.json", topic, payload);
}

void test_default_helpers_joints()
{
    RecordingClient client;
    IMqttClient& mqtt = client;

    // DIVERGENCE: the default update_joints_state() publishes the aggregated
    // joint payload (JointAggregatedPayload's keys) on
    // cyberwave/twin/{uuid}/joint_states, whose contract (TwinJointStatesPayload,
    // joint_states.json) is `{"joint_states": {name: position}, "source_type",
    // "timestamp", "session_id"}`. The topic matches; the keys positions,
    // velocities, accelerations, efforts, source_subtype and workload_uuid are
    // not declared there, and the `joint_states` map is never sent.
    // CyberwaveMqttAdapter and CyberwaveMqttClientAdapter override it and send
    // the aggregated shape on cyberwave/joint/{uuid}/update, which matches
    // update.json (checked above).
    mqtt.update_joints_state(kTwin, {{"shoulder_pan_joint", 1.57}, {"elbow_joint", -0.4}}, "",
                             {{"shoulder_pan_joint", 0.0}}, {{"shoulder_pan_joint", 1.2}}, kTimestamp,
                             "c25a1938-16fa-47e7-b941-5792d375bd3d", "cw-sdk-5f2a9c", "openvla",
                             {{"shoulder_pan_joint", 0.0}});
    auto [topic, payload] = last_published(client.published, "IMqttClient::update_joints_state");
    known_divergence("IMqttClient::update_joints_state (default)", "twin/v1/joint_states.json", topic, payload,
                     {"accelerations: sent, not in the fixture", "efforts: sent, not in the fixture",
                      "positions: sent, not in the fixture", "source_subtype: sent, not in the fixture",
                      "velocities: sent, not in the fixture", "workload_uuid: sent, not in the fixture"},
                     Rules{{"joint_states"}, {}});

    mqtt.update_joint_targets(kTwin, {{"_1", 0.5}, {"_2", 0.31}}, "", {{"_1", 0.0}}, {{"_1", 1.2}}, kTimestamp,
                              "c25a1938-16fa-47e7-b941-5792d375bd3d", "cw-sdk-5f2a9c", "openvla", {{"_1", 0.0}});
    std::tie(topic, payload) = last_published(client.published, "IMqttClient::update_joint_targets");
    expect_matches("IMqttClient::update_joint_targets (default)", "joint/v1/update.json", topic, payload, kJointMaps,
                   declared_targets());
}

// The checker itself: a wrong type, an unknown key and a wrong topic are
// each reported, so a passing check above means something.
void test_checker_reports_differences()
{
    const std::string topic = std::string("cyberwave/twin/") + kTwin + "/position";
    check(contract::differences("twin/v1/position.json", topic,
                                R"({"source_type":"sim","type":"position","position":{"x":1.0,"y":0.0,"z":0.0},)"
                                R"("timestamp":1.5,"session_id":"s"})")
              .empty(),
          "a fixture-shaped message has no differences");
    const auto found = contract::differences("twin/v1/position.json", "dev/" + topic,
                                             R"({"position":{"x":1,"y":0.0,"w":0.0},"timestamp":"now","extra":null})");
    const std::vector<std::string> expected = {
        "extra: sent, not in the fixture",
        "position.w: sent, not in the fixture",
        "position.x: sent integer, fixture has float",
        "timestamp: sent string, fixture has float",
        "topic: sent dev/" + topic + ", fixture has " + topic,
    };
    if (found != expected)
    {
        std::string text;
        for (const auto& item : found)
            text += "\n    " + item;
        contract::fail("the checker reported:" + text);
    }
    std::printf("ok    checker reports topic, field and type differences\n");
}

} // namespace

int main()
{
    // The fixture topics carry no prefix; keep the developer's environment out.
    unsetenv("CYBERWAVE_MQTT_TOPIC_PREFIX");
    unsetenv("CYBERWAVE_ENVIRONMENT");
    unsetenv("ENVIRONMENT");
    unsetenv("CYBERWAVE_MQTT_MAX_PAYLOAD_BYTES");

    test_checker_reports_differences();
    test_real_client_pose();
    test_real_client_gps();
    test_real_client_single_joint();
    test_real_client_aggregated_joints();
    test_default_helpers_pose();
    test_default_helpers_joints();
    std::printf("test_mqtt_contract_fixtures: all checks passed\n");
    return 0;
}
