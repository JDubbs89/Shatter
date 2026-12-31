#include "backend/pipewire/vban.hpp"
#include "control/device_link.hpp"
#include "../../companions/network.hpp"
#include "../../companions/peer.hpp"

extern "C" {
#include <pipewire/conf.h>
}
#include <pipewire/properties.h>
#include <gtest/gtest.h>
#include <memory>

using shatter::mixer::DeviceLink;
using shatter::backend::vban_arguments;
using shatter::control::parse_link;

TEST(DeviceLink, ParserAndEndpointValidation)
{
    DeviceLink link;
    std::string error;
    EXPECT_TRUE(parse_link("send Desk --encrypt", link, error));
    EXPECT_TRUE(link.encrypted);
    EXPECT_FALSE(parse_link("send Desk --encrypt extra", link, error));
    EXPECT_FALSE(parse_link("stop Desk --encrypt", link, error));
    EXPECT_FALSE(parse_link("peer Desk 192.168.1.9", link, error));
    ASSERT_TRUE(parse_link("peer Desk", link, error));
    EXPECT_EQ(link.action, DeviceLink::Action::peer);
    EXPECT_FALSE(link.encrypted);
    EXPECT_TRUE(parse_link("channels Desk", link, error));
    EXPECT_TRUE(parse_link("share Desk app:music edit", link, error));
    EXPECT_EQ(link.source, "app:music");
    EXPECT_EQ(link.access, "edit");
    EXPECT_FALSE(parse_link("share Desk app:music admin", link, error));
    EXPECT_TRUE(parse_link("edit Desk 1.2 mute", link, error));
    EXPECT_FALSE(parse_link("edit Desk 1.2 rename", link, error));
    EXPECT_TRUE(parse_link("browse", link, error));
    EXPECT_TRUE(parse_link("receive Phone@Saaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa 01234567", link, error));
    EXPECT_EQ(link.name, "Phone");
    EXPECT_FALSE(parse_link("receive Phone@Saaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa 1234567", link, error));
    EXPECT_FALSE(parse_link("receive Phone 10.0.0.1 70000", link, error));
    EXPECT_FALSE(parse_link("receive Phone 10.0.0.1 -1", link, error));
    EXPECT_FALSE(parse_link("receive bad} 10.0.0.1", link, error));
    EXPECT_FALSE(parse_link("send 1234567890123456 10.0.0.1", link, error));
    EXPECT_FALSE(parse_link("stop Desk trailing", link, error));
    EXPECT_FALSE(parse_link("list trailing", link, error));
    EXPECT_TRUE(vban_arguments({DeviceLink::Action::send, "Desk"}, 0).empty());
}

static auto props(const std::string& text)
{
    return std::unique_ptr<pw_properties, decltype(&pw_properties_free)>(
        pw_properties_new_string(text.c_str()), pw_properties_free);
}

TEST(DeviceLink, PipeWireRulesRequireMatchingAudioNameAndPeer)
{
    auto args = props(vban_arguments({DeviceLink::Action::receive, "Phone"}, 6990));
    ASSERT_TRUE(args);
    EXPECT_STREQ(pw_properties_get(args.get(), "source.port"), "6990");
    const auto* rules = pw_properties_get(args.get(), "stream.rules");
    ASSERT_NE(rules, nullptr);
    const auto match = [&](std::string properties) {
        bool created = false;
        auto input = props(properties);
        pw_conf_match_rules(rules, std::strlen(rules), nullptr, &input->dict,
            [](void* result, const char*, const char* action, const char*, size_t) {
                *static_cast<bool*>(result) = std::string_view(action) == "create-stream";
                return 0;
            }, &created);
        return created;
    };
    EXPECT_TRUE(match("sess.media=audio sess.name=Phone vban.ip=127.0.0.1"));
    EXPECT_FALSE(match("sess.media=audio sess.name=Phone vban.ip=10.0.0.8"));
    EXPECT_FALSE(match("sess.media=audio sess.name=Other vban.ip=127.0.0.1"));
    EXPECT_FALSE(match("sess.media=midi sess.name=Phone vban.ip=127.0.0.1"));
    auto stream = props(pw_properties_get(args.get(), "stream.props"));
    EXPECT_EQ(shatter::mixer::device_link_key(pw_properties_get(stream.get(), "application.id"), ""), "Phone");
    EXPECT_EQ(shatter::mixer::device_link_key("", pw_properties_get(stream.get(), "node.name")), "Phone");
    EXPECT_STREQ(pw_properties_get(stream.get(), "media.class"), "Stream/Output/Audio");
}

TEST(DeviceLink, SenderIsExplicitOnly)
{
    auto args = props(vban_arguments({DeviceLink::Action::send, "Return"}, 7000));
    auto stream = props(pw_properties_get(args.get(), "stream.props"));
    EXPECT_STREQ(pw_properties_get(stream.get(), "node.autoconnect"), "false");
    EXPECT_STREQ(pw_properties_get(stream.get(), "node.dont-fallback"), "true");
    EXPECT_STREQ(pw_properties_get(stream.get(), "node.name"), "vban.Return");
    EXPECT_STREQ(pw_properties_get(args.get(), "audio.rate"), "48000");
    EXPECT_STREQ(pw_properties_get(args.get(), "audio.format"), "S16LE");
}

TEST(DeviceLink, NativeWireFormatRejectsUnrelatedTruncatedAndStalePackets)
{
    using namespace shatter::link;
    Codec tx("Phone"), rx("Phone"), other("Other");
    Packet bytes{};
    std::int16_t samples[] = {1,-1,2,-2};
    tx.sequence = 0xffffffffu;
    int n = tx.encode(bytes, samples, 2);
    EXPECT_EQ(n, 36);
    EXPECT_EQ(std::memcmp(bytes.data(), "VBAN\x03\x01\x01\x01Phone", 13), 0);
    EXPECT_EQ(std::memcmp(bytes.data()+28, samples, 8), 0);
    EXPECT_EQ(other.decode(bytes, n), 0);
    EXPECT_EQ(rx.decode(bytes, n-1), 0);
    EXPECT_EQ(rx.decode(bytes, n), 2);
    EXPECT_EQ(rx.decode(bytes, n), 0);
    auto old = bytes;
    n = tx.encode(bytes, nullptr, 256);
    EXPECT_EQ(rx.decode(bytes, n), 256);
    EXPECT_EQ(rx.decode(old, 36), 0);
    EXPECT_EQ(tx.encode(bytes, nullptr, 257), 0);
}

TEST(DeviceLink, SenderFirstAndPeerAuthentication)
{
    using namespace shatter::link;
    for (bool secure : {false,true}) for (bool peer : {false, true}) {
        Pairing host("Desk","",peer,secure);
        ASSERT_TRUE(valid_code(host.code));
        EXPECT_EQ(host.beacon(),(secure ? "SHL2 " : "SHL1 ")+host.offer+host.publicKey);
        DeviceLink parsed;
        std::string error;
        ASSERT_TRUE(parse_link("receive "+host.offer+" "+host.code,parsed,error));
        EXPECT_EQ(parsed.encrypted,secure);
        EXPECT_EQ(parsed.action,peer ? DeviceLink::Action::peer : DeviceLink::Action::receive);
        Pairing sub(host.offer,host.code);
        Pairing other(host.offer,host.code);
        ASSERT_TRUE(sub.prepare(host.publicKey));
        ASSERT_TRUE(other.prepare(host.publicKey));
        Packet packet{};
        Codec codec("Desk");
        int n = codec.encode(packet,nullptr,100);
        EXPECT_TRUE(host.wrap(packet.data(),n).empty());
        auto request = sub.request();
        auto ack = host.accept(request);
        ASSERT_FALSE(ack.empty());
        EXPECT_TRUE(host.beacon().empty());
        EXPECT_TRUE(host.accept(other.request()).empty());
        EXPECT_EQ(host.accept(request),ack);
        EXPECT_FALSE(other.confirm(ack));
        ASSERT_TRUE(sub.confirm(ack));
        EXPECT_TRUE(host.wrap(packet.data(),n).empty());
        auto heartbeat = sub.heartbeat();
        EXPECT_FALSE(sub.live(heartbeat));
        EXPECT_TRUE(host.live(heartbeat));
        EXPECT_FALSE(host.live(heartbeat));
        EXPECT_TRUE(sub.live(host.heartbeat()));
        auto frame = host.wrap(packet.data(),n);
        if (secure) {
            EXPECT_EQ(frame.size(),n+28);
            EXPECT_FALSE(sub.unwrap("DATA"+frame.substr(4),packet));
            EXPECT_FALSE(sub.unwrap(frame.substr(0,frame.size()-1),packet));
        }
        auto original = packet;
        auto tampered = frame;
        tampered[48] ^= 1;
        EXPECT_FALSE(sub.unwrap(tampered,packet));
        EXPECT_FALSE(host.unwrap(frame,packet));
        EXPECT_EQ(sub.unwrap(frame,packet),n);
        EXPECT_EQ(packet,original);
        EXPECT_FALSE(sub.unwrap(frame,packet));
        EXPECT_EQ(host.unwrap(sub.wrap(packet.data(),n),packet),peer ? n : 0);
    }
}

TEST(DeviceLink, ExpiryWrongCodeAndAddressPinning)
{
    using namespace shatter::link;
    Pairing sender("Voice","");
    Pairing valid(sender.offer,sender.code);
    Pairing wrong(sender.offer,sender.code=="00000000" ? "11111111" : "00000000");
    for(int i=0;i<5;++i) {
        Pairing attempt(sender.offer,wrong.code);
        EXPECT_TRUE(sender.accept(attempt.request()).empty());
        EXPECT_TRUE(sender.accept(attempt.request()).empty());
        if (i<4) EXPECT_FALSE(sender.expired());
    }
    EXPECT_TRUE(sender.expired());
    EXPECT_TRUE(sender.accept(valid.request()).empty());
    valid.deadline = Clock::now();
    EXPECT_TRUE(valid.request().empty());
    Subscription sub{address(123,8000),"aa:bb:cc:dd:ee:ff"};
    EXPECT_TRUE(sub.accepts(address(123,8000),sub.mac));
    EXPECT_FALSE(sub.accepts(address(456,8000),sub.mac));
    EXPECT_FALSE(sub.accepts(address(123,9000),sub.mac));
    EXPECT_FALSE(sub.accepts(address(123,8000),"aa:bb:cc:dd:ee:01"));
}

namespace {
// Exercise both real endpoint workers without relying on LAN access in CI.
struct MemoryDatagram {
    using Address = shatter::link::Address;
    inline static std::mutex lock;
    inline static std::map<int,MemoryDatagram*> sockets;
    inline static int nextPort = 20000;
    std::deque<std::pair<Address,std::string>> packets;
    int port;
    MemoryDatagram(bool discovery = false) {
        std::lock_guard guard(lock);
        port = discovery ? shatter::link::discovery_port : nextPort++;
        sockets[port] = this;
    }
    ~MemoryDatagram() {
        std::lock_guard guard(lock);
        sockets.erase(port);
    }
    bool send(Address dest, const std::string& data) {
        std::lock_guard guard(lock);
        if (auto it = sockets.find(ntohs(dest.sin_port)); it != sockets.end())
            it->second->packets.emplace_back(shatter::link::address(INADDR_LOOPBACK,port),data);
        return true;
    }
    bool read(Address& a, std::string& data) {
        std::lock_guard guard(lock);
        if (packets.empty()) return false;
        a = packets.front().first;
        data = std::move(packets.front().second);
        packets.pop_front();
        return true;
    }
};
}

TEST(DeviceLink, TwoConsoleWorkersDiscoverPairAndExchangeStereo)
{
    using namespace shatter::link;
    AudioEndpoint<MemoryDatagram> first("Desk","",true,nullptr,0,true);
    ASSERT_TRUE(first.state().starts_with("Code "));
    EXPECT_FALSE(first.send_peer(peer::manifest({})));
    AudioEndpoint<MemoryDatagram> second(first.id(),first.state().substr(5,8));
    auto deadline = Clock::now()+3s;
    while ((!first.paired() || !second.paired()) && Clock::now()<deadline)
        std::this_thread::sleep_for(10ms);
    ASSERT_TRUE(first.paired()) << first.state();
    ASSERT_TRUE(second.paired()) << second.state();
    const auto exchange = [&](auto& from, auto& to, const std::string& data) {
        EXPECT_TRUE(from.send_peer(data));
        auto limit = Clock::now()+3s;
        while (Clock::now()<limit) {
            if (auto batch = to.receive_peer(); !batch.empty()) return batch.front();
            std::this_thread::sleep_for(5ms);
        }
        return std::string();
    };
    const float samples[]{0.5f,-0.5f,2.f,-2.f};
    const auto audio = peer::audio(3,samples,2);
    EXPECT_EQ(peer::audio_id(audio),3u);
    EXPECT_EQ(exchange(first,second,audio),audio);
    EXPECT_EQ(exchange(second,first,peer::manifest({})),peer::manifest({}));
    // A console peer carries shared channels only, never an implicit mix.
    EXPECT_FALSE(first.write(samples,1));
}

TEST(DeviceLink, PeerGrantsLimitWhatTheOtherConsoleCanDo)
{
    using namespace shatter::link::peer;
    Grants grants;
    Channels remote;
    std::vector<std::string> applied;
    const auto apply = [&](const std::string& data) {
        return grants.apply(data,[&](const auto& source,const auto& action){
            applied.push_back(source+" "+action);
            return true;
        });
    };
    EXPECT_FALSE(grants.set("app:music","admin"));
    ASSERT_TRUE(grants.set("app:music","route"));
    auto id = grants.sources.at("app:music");
    grants.channels.at(id).name = "Music \"live\"";
    ASSERT_TRUE(parse_manifest(manifest(grants.channels),remote));
    EXPECT_EQ(remote.at(id).name,"Music \"live\"");
    EXPECT_FALSE(remote.at(id).edit);
    EXPECT_TRUE(request(remote.at(id),"down").empty());
    // A listener that forges an edit request is still refused.
    auto forged = remote.at(id);
    forged.edit = true;
    EXPECT_FALSE(apply(request(forged,"down")));

    ASSERT_TRUE(grants.set("app:music","edit"));
    ASSERT_TRUE(parse_manifest(manifest(grants.channels),remote));
    const auto edit = request(remote.at(id),"mute");
    EXPECT_TRUE(request(remote.at(id),"rename").empty());
    EXPECT_TRUE(apply(edit));
    EXPECT_EQ(applied,std::vector<std::string>{"app:music mute"});
    // Changing or revoking access invalidates requests already in flight.
    ASSERT_TRUE(grants.set("app:music","route"));
    EXPECT_FALSE(apply(edit));
    ASSERT_TRUE(grants.set("app:music","off"));
    EXPECT_FALSE(apply(edit));
    EXPECT_TRUE(grants.channels.empty());
    for (size_t i=0;i<limit;++i) EXPECT_TRUE(grants.set("app:"+std::to_string(i),"route"));
    EXPECT_FALSE(grants.set("app:extra","route"));
    EXPECT_FALSE(parse_manifest(padded("MAP1 9"),remote));
    EXPECT_FALSE(parse_manifest(padded("MAP1 1 1 1 0 0 40 \"Loud\""),remote));
}

TEST(DeviceLink, EncryptedInvitationRequiresMatchingProofAndKeys)
{
    using namespace shatter::link;
    Pairing sender("Music","",false,true);
    Pairing wrong(sender.offer, sender.code=="12345678" ? "00000000" : "12345678");
    EXPECT_FALSE(wrong.prepare(""));
    EXPECT_TRUE(wrong.request().empty());
    ASSERT_TRUE(wrong.prepare(sender.publicKey));
    EXPECT_TRUE(sender.accept(wrong.request()).empty());
    Pairing plain("Music","");
    auto downgraded = sender.offer;
    downgraded[downgraded.find('@')+1]='S';
    Pairing other(downgraded,sender.code);
    EXPECT_TRUE(sender.accept(other.request()).empty());
    EXPECT_FALSE(sender.paired);
    EXPECT_TRUE(plain.accept(wrong.request()).empty());
}
