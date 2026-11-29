#include <gtest/gtest.h>
#include "simulator.hpp"
#include "cachelet/policies/lru_policy.hpp"

#include "cachelet/cache.hpp"
#include "cachelet/policies/approx_lru_policy.hpp"

#include <string>
#include <vector>
#include <random>
#include <memory>

using namespace Cachelet;

TEST(SimulatorTest, EmptyRequests){
    LruPolicy p;
    sim::SimResult res = sim::simulate({}, 2, p);
    EXPECT_EQ(res.hits, 0u);
    EXPECT_EQ(res.misses, 0u);
}

// the results of this are affected by our choice of LRU!
TEST(SimulatorTest, OneCapacityMiss){
    LruPolicy p;
    sim::SimResult res = sim::simulate({"Markham", "Brampton", "Toronto", "Kingston", "Thunder Bay", "Markham", "Guelph", "Hamilton"},
                                        4, p); // Note Markham is key #1 and key #6 (gets evicted when Thunder Bay enters)
    EXPECT_EQ(res.hits, 0u);
    EXPECT_EQ(res.misses, 8u);
}

// the results of this are affected by our choice of LRU!
TEST(SimulatorTest, ThreeCapacityMisses){
    LruPolicy p;
    sim::SimResult res = sim::simulate({"Daegu", "Busan", "Daejeon", "Pohang", "Daegu", "Sejong", "Busan", "Gwangju", "Incheon", "Pohang"}, 3, p);
    // where the misses are Daegu (state is Pohang->Daejeon->Busan)
    // Busan (state is Sejong->Daegu->Pohang)
    // Pohang (state is Incheon->Gwangju->Busan)
    EXPECT_EQ(res.hits, 0u);
    EXPECT_EQ(res.misses, 10u);
}

TEST(SimulatorTest, AllColdMisses){ // e.g. all keys never seen before so misses by nature
    LruPolicy p;
    sim::SimResult res = sim::simulate({"Ayacucho", "Cusco", "Lima", "Chimbote", "Tacna"}, 10, p);
    EXPECT_EQ(res.hits, 0u);
    EXPECT_EQ(res.misses, 5u);
}

TEST(SimulatorTest, RepeatedKey){ // such that the first is a miss but subsequent reqs are hits
    LruPolicy p;
    sim::SimResult res = sim::simulate({"Walla Walla", "Walla Walla", "Walla Walla"}, 5, p);
    EXPECT_EQ(res.hits, 2u);
    EXPECT_EQ(res.misses, 1u);
}

TEST(SimulatorTest, AlternatingKeysCapacityOne){
    LruPolicy p;
    sim::SimResult res = sim::simulate({"Le Mans", "Le Havre", "Le Mans", "Le Havre"}, 1, p);
    EXPECT_EQ(res.hits, 0u);
    EXPECT_EQ(res.misses, 4u);
}

// results of this test are policy dependent!
TEST(SimulatorTest, PolicyDependent){
    LruPolicy p;
    sim::SimResult res = sim::simulate({"Temuco", "Valdivia", "Temuco", "Arica", "Valdivia"}, 2, p);
    EXPECT_EQ(res.hits, 1u); // Temuco
    EXPECT_EQ(res.misses, 4u);
}

TEST(SimulatorTest, CapacityZero){
    LruPolicy p;
    EXPECT_DEATH(sim::simulate({"Yogyakarta", "Palembang", "Medan", "Pontianak"}, 0, p), "");
}

// === ensure that the cache's behavior matches simulate's miss ratio for all policies ===
// use simulate as the source of truth since it's been checked against libCacheSim

namespace {
    constexpr std::size_t CACHE_CAPACITY = 50; // Must be >= 10 due to s3-fifo's 10% rule for small queue sizing
    constexpr std::size_t POSSIBLE_KEY_COUNT = 10 * CACHE_CAPACITY; // enough to make evictions frequent
    constexpr std::size_t REQUEST_COUNT = 50000;
    constexpr std::size_t SEED = 12345; // arb

    std::vector<std::string> gen_random_trace(){
        std::mt19937 rng(SEED);
        std::vector<double> key_weightings(POSSIBLE_KEY_COUNT); 
        // arbitrary give some weightings to certain keys to mimic hotness/coldness
        for(std::size_t i = 0; i < POSSIBLE_KEY_COUNT; i++){
            key_weightings[i] = 1.0 / static_cast<double>(i + 1); // key 1 has w = 1, key 2 has w = 1/2, etc
        }

        std::discrete_distribution<std::size_t> gen_key(key_weightings.begin(), key_weightings.end());
        std::vector<std::string> trace;
        trace.reserve(REQUEST_COUNT); // allocates room
        for(std::size_t i = 0; i < REQUEST_COUNT; i++){
            trace.push_back(std::to_string(gen_key(rng)));
        }
        return trace;
    }

    class CrossCheckTest : public ::testing::TestWithParam<std::string> {};

    TEST_P(CrossCheckTest, CacheMatchesSimulate){
        const std::vector<std::string> trace = gen_random_trace();
        std::string policy_name = GetParam();
        auto sim_policy = policy_name == "approx-lru" ? std::make_unique<Cachelet::ApproxLruPolicy>(5, SEED) // approx-lru uses a hardcoded seed by default
        : Cachelet::make_policy(policy_name, CACHE_CAPACITY, std::nullopt);
        auto cache_policy = policy_name == "approx-lru" ? std::make_unique<Cachelet::ApproxLruPolicy>(5, SEED) // approx-lru uses a hardcoded seed by default
        : Cachelet::make_policy(policy_name, CACHE_CAPACITY, std::nullopt);

        Cachelet::sim::SimResult sim_result = Cachelet::sim::simulate(trace, CACHE_CAPACITY, *sim_policy);
        Cachelet::Cache cache(*cache_policy, CACHE_CAPACITY);

        std::size_t cache_hits = 0;
        std::size_t cache_misses = 0;
        for(const std::string &key : trace){
            if(cache.get(key)){
                cache_hits++;
            } else {
                cache_misses++;
                cache.set(key, "ARBITRARY_VALUE"); //default cache behavior doesnt insert on miss
            }
        }
        
        ASSERT_GT(sim_result.misses, POSSIBLE_KEY_COUNT); // eviction needs to have happened, or the test always passes
        EXPECT_EQ(cache_hits, sim_result.hits);
        EXPECT_EQ(cache_misses, sim_result.misses);
        EXPECT_EQ(cache.size(), CACHE_CAPACITY);
    }

    INSTANTIATE_TEST_SUITE_P(AllPolicies, CrossCheckTest, ::testing::Values
        ("lru", "fifo", "sieve", "s3fifov0", "approx-lru"), [](const auto &info){
            // more detailed instance names; without this lambda, simple indices are used
            std::string n = info.param;
            for(char &c : n){
                if(c == '-'){
                    c = '_'; // for approx-lru, since gtest rejects - in names
                }
            }
            return n;
        });   
}