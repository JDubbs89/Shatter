#include "backend/pipewire/default_sink.hpp"
#include "backend/pipewire/device_identity.hpp"
#include "mixer/identifiers.hpp"

#include <gtest/gtest.h>

TEST(PipeWireIdentity, BluetoothPlaybackSurvivesProfileChanges)
{
    using shatter::backend::bluetooth_output_identity;
    const auto id = bluetooth_output_identity("bluez_output.AA_BB_CC_DD_EE_FF.1");
    EXPECT_EQ(id, "bluez:AA:BB:CC:DD:EE:FF");
    EXPECT_EQ(id, bluetooth_output_identity("bluez_output.aa:bb:cc:dd:ee:ff.2"));
    EXPECT_NE(id, bluetooth_output_identity("bluez_output.AA_BB_CC_DD_EE_11.1"));
    EXPECT_TRUE(bluetooth_output_identity("bluez_output.Headphones").empty());
    EXPECT_TRUE(bluetooth_output_identity("bluez_output.AA_BB_CC_DD_EE_FF0").empty());
    EXPECT_TRUE(bluetooth_output_identity("bluez_input.AA_BB_CC_DD_EE_FF.1").empty());
}

TEST(PipeWireIdentity, ReadsDefaultDeviceNameAndRejectsMixerIngress)
{
    using shatter::backend::default_sink_name;
    EXPECT_EQ(default_sink_name(R"({ "name" : "bluez_output.AA_BB_CC_DD_EE_FF.1" })"),
              "bluez_output.AA_BB_CC_DD_EE_FF.1");
    EXPECT_EQ(default_sink_name(R"({"other":1,"name":"alsa_output.pci-0"})"), "alsa_output.pci-0");
    EXPECT_TRUE(default_sink_name(R"({"name":"shatter.stream.42"})").empty());
    EXPECT_TRUE(default_sink_name(R"({"name":null})").empty());
    EXPECT_TRUE(default_sink_name("invalid").empty());
}

TEST(PipeWireIdentity, DeviceLinksKeepTheirIdentityInShows)
{
    using shatter::mixer::stable_device_identity;
    EXPECT_EQ(stable_device_identity("device-link:vban.Phone", "VBAN Phone"), "device-link:vban.Phone");
    EXPECT_EQ(stable_device_identity("device:device-link:vban.Phone", ""), "device-link:vban.Phone");
    EXPECT_EQ(stable_device_identity("alsa:0", "Speakers"), "device:alsa:0");
}
