#include <gtest/gtest.h>

#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "mixer/audio_backend_test_support.hpp"
#include "mixer/engine.hpp"

namespace shatter::mixer {
namespace {
using test_detail::MemoryBackend;

template<class Backend>
concept HasNativeGain = requires(Backend& backend, std::string& error) {
    backend.set_app_gain_db("Music", 0.0F, error);
};
static_assert(!HasNativeGain<MemoryBackend>);
static_assert(MixingBackend<MemoryBackend>);
static_assert(!MixingBackend<test_detail::DiscoveryBackend>);

TEST(EngineTest, VirtualControlsAndDiscoveryUseOneConcreteBackend)
{
    auto native = std::make_unique<MemoryBackend>();
    auto* original = native.get();
    Engine<MemoryBackend> engine(std::move(native));
    IControl& control = engine;
    std::string error;

    ASSERT_TRUE(control.start(error)) << error;
    backend::IAudioBackend& discovery = control.backend();
    std::vector<backend::Endpoint> endpoints;
    ASSERT_TRUE(discovery.enumerate_endpoints(endpoints, error)) << error;
    ASSERT_TRUE(control.set_app_gain_db("Music", -6.0F, error)) << error;

    EXPECT_EQ(&discovery, original);
    EXPECT_EQ(original->starts, 1);
    ASSERT_EQ(endpoints.size(), 1);
    EXPECT_EQ(endpoints[0].id, "memory-output");
    EXPECT_EQ(endpoints[0].kind, backend::EndpointKind::playback_device);
    EXPECT_NEAR(original->apps[0].target_gain.load(), 0.5011872F, 0.000001F);
    control.stop();
    EXPECT_FALSE(discovery.available());
}

TEST(EngineTest, FailedDiscoveryDoesNotReplaceThePreviousSnapshot)
{
    Engine<MemoryBackend> engine;
    std::vector<backend::Endpoint> endpoints{{"previous", "", "", backend::EndpointKind::playback_device, {}, {}}};
    std::string error;

    EXPECT_FALSE(engine.backend().enumerate_endpoints(endpoints, error));

    ASSERT_EQ(endpoints.size(), 1);
    EXPECT_EQ(endpoints[0].id, "previous");
    EXPECT_EQ(error, "not running");
}

TEST(EngineTest, DiscoveryOnlyAdapterNeedsNoMixerOrBufferStubs)
{
    Engine<test_detail::DiscoveryBackend> engine;
    IControl& control = engine;
    std::string error;

    EXPECT_FALSE(control.set_app_gain_db("Music", -6.0F, error));
    EXPECT_EQ(error, "discovery only");
    EXPECT_FALSE(control.make_output("Monitor", false, error));
    EXPECT_EQ(error, "discovery only");
    EXPECT_FALSE(control.load_config("default", error));
    EXPECT_EQ(error, "discovery only");
    control.begin_shutdown_fade();
    control.pause_streams_for_shutdown();
}

TEST(EngineTest, InvalidGainIsRejectedWithoutChangingTheMixerTarget)
{
    constexpr float invalid[] = {-61.0F, 13.0F, std::numeric_limits<float>::infinity(),
                                  std::numeric_limits<float>::quiet_NaN()};
    for (const float value : invalid) {
        SCOPED_TRACE(value);
        auto native = std::make_unique<MemoryBackend>();
        auto* state = native.get();
        Engine<MemoryBackend> engine(std::move(native));
        std::string error;

        EXPECT_FALSE(engine.set_app_gain_db("Music", value, error));

        EXPECT_EQ(error, "gain must be between -60 dB and +12 dB");
        EXPECT_FLOAT_EQ(state->apps[0].target_gain.load(), 1.0F);
    }
}

TEST(EngineTest, FadersMuteAndRenameOperateOnSharedChannelState)
{
    auto native = std::make_unique<MemoryBackend>();
    auto* state = native.get();
    Engine<MemoryBackend> engine(std::move(native));
    std::string error;

    ASSERT_TRUE(engine.rename_app("app-music", "Player", error)) << error;
    ASSERT_TRUE(engine.set_app_muted("Player", true, error)) << error;
    ASSERT_TRUE(engine.set_fader_db("app", "Player", 100.0F, false, error)) << error;
    EXPECT_NEAR(state->apps[0].target_gain.load(), 3.9810717F, 0.000001F);
    ASSERT_TRUE(engine.set_fader_db("app", "Player", 0.0F, true, error)) << error;

    EXPECT_EQ(state->apps[0].name, "Player");
    EXPECT_TRUE(state->apps[0].muted.load());
    EXPECT_FLOAT_EQ(state->apps[0].target_gain.load(), 0.0F);
    EXPECT_NE(engine.fader_status().find("Player"), std::string::npos);
}

TEST(EngineTest, FitsFadersAndFilteredMetersWithoutLosingTheLevel)
{
    auto native = std::make_unique<MemoryBackend>();
    native->apps[0].name = std::string(100, 'x');
    Engine<MemoryBackend> engine(std::move(native));
    for (const std::size_t width : {36, 40, 60, 72, 80, 100, 120}) {
        SCOPED_TRACE(width);
        const auto faders = engine.fader_status(width);
        const auto meters = engine.list_meters("app-music", width);
        EXPECT_NE(faders.find("0.0 dB"), std::string::npos);
        EXPECT_NE(meters.find("app-music"), std::string::npos);
        EXPECT_EQ(meters.find("Playback"), std::string::npos);
        std::istringstream lines(faders + meters);
        std::string line;
        while (std::getline(lines, line)) {
            EXPECT_LE(line.size(), width);
            if (line.find("-O") != std::string::npos) EXPECT_NE(line.find("0.0 dB"), std::string::npos);
        }
    }
    EXPECT_NE(engine.list_meters().find("app | app-music"), std::string::npos);
}

TEST(EngineTest, LiveSnapshotKeepsStableSelectorsAndReflectsControlChanges)
{
    auto native = std::make_unique<MemoryBackend>();
    auto* state = native.get();
    Engine<MemoryBackend> engine(std::move(native));
    std::string error;
    ASSERT_TRUE(engine.set_app_muted("app-music", true, error));
    ASSERT_TRUE(engine.adjust_fader_db("output", "output-0", -6.0F, false, error));
    const auto initial = engine.channel_snapshot();
    ASSERT_EQ(initial.size(), 4U);
    EXPECT_EQ(initial[0].id, "app-music");
    EXPECT_TRUE(initial[0].muted);
    EXPECT_EQ(initial[1].id, "stream-1");
    EXPECT_EQ(initial[2].id, "output-0");
    EXPECT_NEAR(initial[2].gain, 0.501187F, 0.00001F);
    state->streams[0].active.store(false);
    const auto current = engine.channel_snapshot();
    ASSERT_EQ(current.size(), 3U);
    EXPECT_EQ(current[1].id, initial[2].id);
}

TEST(EngineTest, MeterGuideFitsTerminalAndKeepsPipedRowsStable)
{
    MemoryBackend backend;
    auto controls = backend.channel_controls();
    for (const auto width : {76U, 80U, 140U}) {
        std::istringstream lines(controls.list_meters("", width));
        EXPECT_NE(lines.str().find("Target -18 dBFS"), std::string::npos);
        EXPECT_NE(lines.str().find("..............|......"), std::string::npos);
        std::string line;
        while (std::getline(lines, line)) EXPECT_LE(line.size(), width);
    }
    EXPECT_EQ(controls.list_meters("", 0).find("Target"), std::string::npos);
}

TEST(EngineTest, SendEditsRequireADirectRouteAndLeaveTheFaderAlone)
{
    MemoryBackend backend;
    auto controls = backend.channel_controls();
    std::string error;
    EXPECT_FALSE(controls.adjust_send_db("stream", "stream-1", "output-0", -1, false, error));
    ASSERT_TRUE(controls.adjust_send_db("app", "app-music", "output-1", -6, false, error));
    EXPECT_FLOAT_EQ(backend.apps[0].target_gain.load(), 1);
    auto levels = controls.routing_snapshot_locked()[0].send_db;
    ASSERT_EQ(levels.size(), 2U);
    EXPECT_FLOAT_EQ(levels[0], 0);
    EXPECT_NEAR(levels[1], -6, 0.001);
    ASSERT_TRUE(controls.adjust_send_db("app", "app-music", "output-1", 0, true, error));
    EXPECT_FLOAT_EQ(backend.apps[0].sends[1].target.load(), 1);
}

TEST(EngineTest, DeviceLinkUsesTheNormalChannelAndSendControls)
{
    MemoryBackend backend;
    backend.apps[0].identity = "device-link:Phone";
    auto controls = backend.channel_controls();
    std::string error;
    EXPECT_TRUE(controls.set_app_gain_db("app-music", -3, error));
    EXPECT_TRUE(controls.adjust_send_db("app", "app-music", "output-1", -6, false, error));
    auto nodes = controls.routing_snapshot_locked();
    EXPECT_EQ(nodes[0].scope, "app");
    EXPECT_EQ(nodes[0].kind, "device link");
    EXPECT_EQ(controls.channel_snapshot()[0].link_kind, "device link");
    backend.apps[0].link_peer = true;
    backend.apps[0].name = "Renamed";
    EXPECT_EQ(controls.routing_snapshot_locked()[0].kind, "peer link");
    EXPECT_EQ(controls.channel_snapshot()[0].link_kind, "peer link");
    EXPECT_NEAR(nodes[0].send_db.at(1), -6, 0.001);
    EXPECT_EQ(nodes[0].send_db.at(0), 0);
}

TEST(EngineTest, RouteSnapshotDistinguishesStreamSendsFromParentAndVirtualOutputs)
{
    MemoryBackend backend;
    backend.outputs[1].capture_source = true;
    backend.streams[0].output_mask.store(2);
    backend.captures[0].in_use = true;
    backend.captures[0].selector_id = "source-mic";
    std::lock_guard lock(backend.mutex);
    auto controls = backend.channel_controls();
    auto nodes = controls.routing_snapshot_locked();
    ASSERT_EQ(nodes.size(), 5U);
    EXPECT_EQ(nodes[0].targets, (std::vector<std::string>{"output-0", "output-1"}));
    EXPECT_EQ(nodes[1].parent, nodes[0].id);
    EXPECT_EQ(nodes[1].targets, (std::vector<std::string>{"output-1"}));
    EXPECT_TRUE(nodes[2].targets.empty());
    EXPECT_EQ(nodes[4].kind, "virtual mic");
    std::string error;
    ASSERT_TRUE(controls.assign_input_output_locked("capture", "source-mic", "output-1", true, error));
    EXPECT_EQ(controls.routing_snapshot_locked()[2].targets, (std::vector<std::string>{"output-1"}));
}

} // namespace
} // namespace shatter::mixer
