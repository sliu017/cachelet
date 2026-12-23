#include <gtest/gtest.h>
#include "cachelet/replication/leaderrepstate.hpp"
#include "cachelet/cache.hpp"
#include "cachelet/dispatch.hpp"
#include "cachelet/resp.hpp"
#include "cachelet/policies/lru_policy.hpp"

#include <algorithm>
#include <cctype>
#include <string>
#include <thread>

using namespace std::chrono_literals;

namespace {
    // simulates how a follower would replay a given snapshot and create a cache state from it
    void replay_snapshot(const std::string &snapshot, Cachelet::Cache &cache){
        std::string bytes = snapshot;
        while(!bytes.empty()){ // keep parsing and dispatching while bytes left
            Cachelet::resp::ParseResult parse_result = Cachelet::resp::parse(bytes);
            ASSERT_EQ(parse_result.status, Cachelet::resp::Status::Complete); // snapshot shouldnt be malformed
            Cachelet::dispatch(cache, parse_result.command);
            bytes.erase(0, parse_result.bytes_consumed);
        }
    }
}

// ----------------------------------- Replication ID -----------------------------------

TEST(LeaderRepStateTest, ReplicationIdIs32Alphanumeric){
    Cachelet::LeaderRepState state(1024);
    const std::string &id = state.get_leader_rep_id();
    EXPECT_EQ(id.size(), 32u); // should gen a 32-sized ID
    EXPECT_TRUE(std::all_of(id.begin(), id.end(), 
        [](unsigned char c){ return std::isalnum(c); }));
}

TEST(LeaderRepStateTest, ReplicationIdIsStable){
    Cachelet::LeaderRepState state(1024);
    std::string first = state.get_leader_rep_id();
    EXPECT_EQ(state.get_leader_rep_id(), first); // reading it doesn't regenerate the ID
}

TEST(LeaderRepStateTest, SeparateInstancesGetDifferentIds){
    Cachelet::LeaderRepState a(1024);
    Cachelet::LeaderRepState b(1024);
    EXPECT_NE(a.get_leader_rep_id(), b.get_leader_rep_id());
}

// ----------------------------------- Snapshot -----------------------------------

TEST(LeaderRepStateTest, EmptyCacheGivesEmptySnapshot){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    Cachelet::LeaderRepState state(1024);
    EXPECT_EQ(state.generate_snapshot(cache), "");
}

TEST(LeaderRepStateTest, SingleKeySnapshotBytes){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    cache.set("Fiji", "Suva");
    Cachelet::LeaderRepState state(1024);
    EXPECT_EQ(state.generate_snapshot(cache), "*3\r\n$3\r\nSET\r\n$4\r\nFiji\r\n$4\r\nSuva\r\n"); // encoded
}

// a follower that loads the snapshot should end up at the same state as the leader
TEST(LeaderRepStateTest, SnapshotRoundTrip){
    Cachelet::LruPolicy p;
    Cachelet::Cache leader(p); // Leader
    leader.set("Fiji", "Suva");
    leader.set("Samoa", "Apia");
    leader.set("Tonga", "Nuku'alofa", 60s); // has a TTL, so it's written with PXAT
    Cachelet::LeaderRepState state(1024);

    Cachelet::LruPolicy follower_p; // Follower
    Cachelet::Cache follower(follower_p);
    replay_snapshot(state.generate_snapshot(leader), follower);

    EXPECT_EQ(follower.size(), 3u);
    EXPECT_EQ(follower.get("Fiji"), "Suva");
    EXPECT_EQ(follower.get("Samoa"), "Apia");
    EXPECT_EQ(follower.get("Tonga"), "Nuku'alofa");
}

// ttl works in the follower's replication as well
TEST(LeaderRepStateTest, SnapshotPreservesTTL){
    Cachelet::LruPolicy p;
    Cachelet::Cache leader(p);
    leader.set("Vanuatu", "Port Vila", 50ms);
    Cachelet::LeaderRepState state(1024);

    Cachelet::LruPolicy follower_p;
    Cachelet::Cache follower(follower_p);
    replay_snapshot(state.generate_snapshot(leader), follower);
    EXPECT_EQ(follower.get("Vanuatu"), "Port Vila");

    std::this_thread::sleep_for(80ms);
    EXPECT_EQ(follower.get("Vanuatu"), std::nullopt); // expires in follower
}

// keys that are already expired (but not yet lazily erased) are left out of the snapshot
TEST(LeaderRepStateTest, SnapshotSkipsExpiredKeys){
    Cachelet::LruPolicy p;
    Cachelet::Cache leader(p);
    leader.set("Kiribati", "Tarawa", 10ms);
    leader.set("Palau", "Ngerulmud");
    std::this_thread::sleep_for(20ms);
    Cachelet::LeaderRepState state(1024);

    // make the assertion more explicitly check the snapshot's encoding rather than the cache state
    // on a key that would expire anyway
    EXPECT_EQ(state.generate_snapshot(leader), "*3\r\n"
                                                "$3\r\n"
                                                "SET\r\n"
                                                "$5\r\n"
                                                "Palau\r\n"
                                                "$9\r\n"
                                                "Ngerulmud\r\n");
}

// ----------------------------------- Follower Positions -----------------------------------

// catches a previous bug where moving the up follower position would not overwrite the old one
TEST(LeaderRepStateTest, SettingFollowerPositionOverwrites){
    Cachelet::LeaderRepState state(1024);
    state.set_follower_fd_to_pos(7, 1);
    state.set_follower_fd_to_pos(7, 5); 
    EXPECT_EQ(state.get_follower_fd_to_pos_map().size(), 1u);
    EXPECT_EQ(state.get_follower_fd_to_pos_map().at(7), 5u);
}

TEST(LeaderRepStateTest, RemoveFollower){
    Cachelet::LeaderRepState state(1024);
    state.set_follower_fd_to_pos(7, 1);
    state.set_follower_fd_to_pos(8, 2);
    state.remove_follower_fd(7);
    state.remove_follower_fd(99); // 99 is not a follower and this should do nothing
    EXPECT_EQ(state.get_follower_fd_to_pos_map().size(), 1u);
    EXPECT_EQ(state.get_follower_fd_to_pos_map().at(8), 2u);
}