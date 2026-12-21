#include <gtest/gtest.h>
#include "cachelet/dispatch.hpp"
#include "cachelet/policies/lru_policy.hpp"
#include "cachelet/replog.hpp"

#include <thread>

using namespace std::chrono_literals;

// ----------------------------------- Case (In)sensitivity -----------------------------------
TEST(DispatchTest, LowercaseCommand){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    std::vector<std::string> cmd = {"set", "Eswatini", "Mbabane"};
    EXPECT_EQ(Cachelet::dispatch(cache, cmd), "+OK\r\n");
    EXPECT_EQ(cache.get("Eswatini"), "Mbabane");
}

TEST(DispatchTest, MixedCaseCommand){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    cache.set("Eswatini", "Mbabane");
    std::vector<std::string> cmd = {"GeT", "Eswatini"};
    EXPECT_EQ(Cachelet::dispatch(cache, cmd), "$7\r\nMbabane\r\n");
}

TEST(DispatchTest, LowercaseOption){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    std::vector<std::string> cmd = {"SET", "Eswatini", "Mbabane", "px", "10"};
    EXPECT_EQ(Cachelet::dispatch(cache, cmd), "+OK\r\n");
    EXPECT_EQ(cache.get("Eswatini"), "Mbabane");
    std::this_thread::sleep_for(20ms);
    EXPECT_EQ(cache.get("Eswatini"), std::nullopt); // px was honored
}

TEST(DispatchTest, KeysAreCaseSensitive){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    std::vector<std::string> set_cmd = {"SET", "Eswatini", "Mbabane"};
    std::vector<std::string> get_cmd = {"GET", "eswatini"};
    Cachelet::dispatch(cache, set_cmd);
    EXPECT_EQ(Cachelet::dispatch(cache, get_cmd), "$-1\r\n"); // different key
}


// ----------------------------------- Ping -----------------------------------

TEST(DispatchTest, Ping){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    std::vector<std::string> cmd = {"PING"};
    EXPECT_EQ(Cachelet::dispatch(cache, cmd), "+PONG\r\n");
}

TEST(DispatchTest, PingTooManyArguments){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    std::vector<std::string> cmd = {"PING", "PONG"};
    EXPECT_EQ(Cachelet::dispatch(cache, cmd), "-ERR wrong number of arguments\r\n");
}

// ----------------------------------- Set -----------------------------------

TEST(DispatchTest, SetKey){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    std::vector<std::string> cmd = {"SET", "Australia", "Canberra"};
    EXPECT_EQ(Cachelet::dispatch(cache, cmd), "+OK\r\n");
    EXPECT_EQ(cache.get("Australia"), "Canberra");
}

TEST(DispatchTest, SetKeyTTL){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    std::vector<std::string> cmd = {"SET", "Australia", "Canberra", "PX", "10"}; // milliseconds
    std::vector<std::string> cmd2 = {"SET", "New Zealand", "Wellington", "EX", "10"}; // seconds
    EXPECT_EQ(Cachelet::dispatch(cache, cmd), "+OK\r\n");
    EXPECT_EQ(Cachelet::dispatch(cache, cmd2), "+OK\r\n");

    EXPECT_EQ(cache.get("Australia"), "Canberra");
    EXPECT_EQ(cache.get("New Zealand"), "Wellington");
    std::this_thread::sleep_for(15ms);

    EXPECT_EQ(cache.get("Australia"), std::nullopt); // Should be expired
    EXPECT_EQ(cache.get("New Zealand"), "Wellington"); // Persists
}

TEST(DispatchTest, SetKeyBadTTL){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    std::vector<std::string> cmd = {"SET", "Bhutan", "Thimphu", "EX", "-5"};
    EXPECT_EQ(Cachelet::dispatch(cache, cmd), "-ERR invalid expire time in 'set' command\r\n");
    EXPECT_EQ(cache.size(), 0);
}

TEST(DispatchTest, SetTooFewArguments){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    std::vector<std::string> cmd = {"SET"};
    EXPECT_EQ(Cachelet::dispatch(cache, cmd), "-ERR wrong number of arguments\r\n");
    EXPECT_EQ(cache.size(), 0);
}

TEST(DispatchTest, SetTooManyArguments){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    std::vector<std::string> cmd = {"SET", "South Africa", "Cape Town", "Pretoria"};
    EXPECT_EQ(Cachelet::dispatch(cache, cmd), "-ERR wrong number of arguments\r\n");
    EXPECT_EQ(cache.size(), 0);
}


// ----------------------------------- Get -----------------------------------


TEST(DispatchTest, GetExistingKey){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    cache.set("Denmark", "Copenhagen");
    std::vector<std::string> cmd = {"GET", "Denmark"};
    EXPECT_EQ(Cachelet::dispatch(cache, cmd), "$10\r\nCopenhagen\r\n");

}

TEST(DispatchTest, GetNonExistingKey){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    std::vector<std::string> cmd = {"GET", "Denmark"};
    EXPECT_EQ(Cachelet::dispatch(cache, cmd), "$-1\r\n");

}

TEST(DispatchTest, GetTooFewArguments){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    std::vector<std::string> cmd = {"GET"};
    EXPECT_EQ(Cachelet::dispatch(cache, cmd), "-ERR wrong number of arguments\r\n");
}

TEST(DispatchTest, GetTooManyArguments){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    std::vector<std::string> cmd = {"GET", "Denmark", "Sweden"};
    EXPECT_EQ(Cachelet::dispatch(cache, cmd), "-ERR wrong number of arguments\r\n");
}

// ----------------------------------- Del -----------------------------------


TEST(DispatchTest, DelExistingKey){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    cache.set("Egypt", "Cairo");
    std::vector<std::string> cmd = {"DEL", "Egypt"};
    EXPECT_EQ(Cachelet::dispatch(cache, cmd), ":1\r\n");
    EXPECT_EQ(cache.get("Egypt"), std::nullopt);
}

TEST(DispatchTest, DelNonExistingKey){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    std::vector<std::string> cmd = {"DEL", "Egypt"};
    EXPECT_EQ(Cachelet::dispatch(cache, cmd), ":0\r\n");

}

TEST(DispatchTest, DelTooFewArguments){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    cache.set("Egypt", "Cairo");
    std::vector<std::string> cmd = {"DEL"};
    EXPECT_EQ(Cachelet::dispatch(cache, cmd), "-ERR wrong number of arguments\r\n");
    EXPECT_EQ(cache.size(), 1);
}


TEST(DispatchTest, DelTooManyArguments){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    cache.set("Egypt", "Cairo");
    cache.set("Libya", "Tripoli");
    std::vector<std::string> cmd = {"DEL", "Egypt", "Libya"};
    EXPECT_EQ(Cachelet::dispatch(cache, cmd), "-ERR wrong number of arguments\r\n");
    EXPECT_EQ(cache.size(), 2);
}


// ----------------------------------- Size -----------------------------------


TEST(DispatchTest, SizeOfEmptyCache){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    std::vector<std::string> cmd = {"DBSIZE"};
    EXPECT_EQ(Cachelet::dispatch(cache, cmd), ":0\r\n");
}

TEST(DispatchTest, SizeOfPopulatedCache){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    cache.set("Bulgaria", "Sofia");
    cache.set("Indonesia", "Jakarta");
    cache.set("East Timor", "Dili");
    std::vector<std::string> cmd = {"DBSIZE"};
    EXPECT_EQ(Cachelet::dispatch(cache, cmd), ":3\r\n");

}

TEST(DispatchTest, SizeTooManyArguments){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    std::vector<std::string> cmd = {"DBSIZE", "5"};
    EXPECT_EQ(Cachelet::dispatch(cache, cmd), "-ERR wrong number of arguments\r\n");

}

// ----------------------------------- Edge Cases -----------------------------------

TEST(DispatchTest, UnknownCommand){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    std::vector<std::string> cmd = {"CHICKENNUGGET"};
    EXPECT_EQ(Cachelet::dispatch(cache, cmd), "-ERR unknown command 'CHICKENNUGGET'\r\n");

}

TEST(DispatchTest, EmptyCommand){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    std::vector<std::string> cmd = {};
    EXPECT_EQ(Cachelet::dispatch(cache, cmd), "");
}


// ----------------------------------- Replication Log -----------------------------------
 
// leader: GET on an expired key erases it within the leader, so must propagate DEL to followers so that state can be aligned
TEST(DispatchTest, ExpiredGetOnLeaderLogsDel){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    Cachelet::RepLog rep_log(1024 * 1024); // 1 MB
    std::vector<std::string> set_cmd = {"SET", "Peru", "Lima", "PX", "10"};
    std::vector<std::string> get_cmd = {"GET", "Peru"};
 
    Cachelet::dispatch(cache, nullptr, rep_log, set_cmd); // Peru->Lima, expires in 10ms
    std::this_thread::sleep_for(15ms); // expires
    EXPECT_EQ(Cachelet::dispatch(cache, nullptr, rep_log, get_cmd), "$-1\r\n"); // client should see a miss
 
    auto [result, value] = rep_log.access_at_index(1); // should see a DEL propagated to the replication log
    EXPECT_EQ(result, Cachelet::RepLog::AccessResult::Accessed);
    EXPECT_EQ(value, "*2\r\n$3\r\nDEL\r\n$4\r\nPeru\r\n");
    EXPECT_EQ(rep_log.access_at_index(2).first, Cachelet::RepLog::AccessResult::NotWritten); // nothing else logged
}
 
// nothing is logged on miss or hit (IF an expiry does not occur)
TEST(DispatchTest, GetMissAndHitLogNothing){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    Cachelet::RepLog rep_log(1024 * 1024);
    std::vector<std::string> set_cmd = {"SET", "Chile", "Santiago"};
    std::vector<std::string> hit_cmd = {"GET", "Chile"};
    std::vector<std::string> miss_cmd = {"GET", "Bolivia"};
 
    Cachelet::dispatch(cache, nullptr, rep_log, set_cmd);
    EXPECT_EQ(Cachelet::dispatch(cache, nullptr, rep_log, hit_cmd), "$8\r\nSantiago\r\n");
    EXPECT_EQ(Cachelet::dispatch(cache, nullptr, rep_log, miss_cmd), "$-1\r\n");
 
    EXPECT_EQ(rep_log.access_at_index(1).first, Cachelet::RepLog::AccessResult::NotWritten); // nothing else logged
}
 
// on a follower, if the key we GET is expired, we don't erase it (as we do with leaders)
// instead, we return null but leave it alone, in order to maintain state across followers/leaders
TEST(DispatchTest, ExpiredGetOnFollowerLogsNothing){
    Cachelet::LruPolicy p;
    Cachelet::Cache cache(p);
    (void)cache.set_node_role(Cachelet::Cache::NodeRole::Follower);
    Cachelet::RepLog rep_log(1024 * 1024);
    std::vector<std::string> set_cmd = {"SET", "Ecuador", "Quito", "PX", "10"};
    std::vector<std::string> get_cmd = {"GET", "Ecuador"};
 
    Cachelet::dispatch(cache, nullptr, rep_log, set_cmd);
    std::this_thread::sleep_for(15ms);
    EXPECT_EQ(Cachelet::dispatch(cache, nullptr, rep_log, get_cmd), "$-1\r\n");
 
    EXPECT_EQ(rep_log.access_at_index(1).first, Cachelet::RepLog::AccessResult::NotWritten);
    EXPECT_EQ(cache.size(), 1u); 
}
