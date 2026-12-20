#include <gtest/gtest.h>
#include "cachelet/replog.hpp"

#include <string>
#include <cstddef>
#include <utility>
#include <optional>

using Cachelet::RepLog;
using Result = Cachelet::RepLog::AccessResult;

namespace {
    std::string cmd(char c, std::size_t len){
        return std::string(len, c); // len repetitions of c for ease of byte counting
    }

    std::pair<Result, std::optional<std::string>> accessed(const std::string &s){
        return {Result::Accessed, s};
    }

    std::pair<Result, std::optional<std::string>> null(Result r){
        return {r, std::nullopt};
    }
}

TEST(RepLogTest, WithEmptyLogZeroIndexIsNotWritten){
    RepLog log(100);
    EXPECT_EQ(log.access_at_index(0), null(Result::NotWritten));
}

TEST(RepLogTest, AccessAtEdges){
    RepLog log(100);
    log.add_to_buffer(cmd('0', 30));
    log.add_to_buffer(cmd('1', 30));
    log.add_to_buffer(cmd('2', 10));
    EXPECT_EQ(log.access_at_index(0), accessed(cmd('0', 30)));
    EXPECT_EQ(log.access_at_index(2), accessed(cmd('2', 10)));
    EXPECT_EQ(log.access_at_index(3), null(Result::NotWritten));
}

TEST(RepLogTest, TrimThenAccess){
    RepLog log(30);
    log.add_to_buffer(cmd('a', 10));
    log.add_to_buffer(cmd('b', 10));
    log.add_to_buffer(cmd('c', 10));
    log.add_to_buffer(cmd('d', 10)); // a is then trimmed
 
    EXPECT_EQ(log.access_at_index(0), null(Result::Trimmed));
    EXPECT_EQ(log.access_at_index(1), accessed(cmd('b', 10))); 
    EXPECT_EQ(log.access_at_index(3), accessed(cmd('d', 10)));
    EXPECT_EQ(log.access_at_index(4), null(Result::NotWritten));
}

TEST(RepLogTest, RepeatedTrimsKeepIndicesConsistent){
    RepLog log(30);
    for(char c = 'a'; c < 'a' + 10; c++){ // abcdefghij
        log.add_to_buffer(cmd(c, 10));
    }
    // only [7]->h, [8]->i, [9]->j left
    EXPECT_EQ(log.access_at_index(6), null(Result::Trimmed));
    EXPECT_EQ(log.access_at_index(7), accessed(cmd('h', 10)));
    EXPECT_EQ(log.access_at_index(9), accessed(cmd('j', 10)));
    EXPECT_EQ(log.access_at_index(10), null(Result::NotWritten));
}

TEST(RepLogTest, CommandLargerThanMaxTrimsEverything){
    RepLog log(30);
    log.add_to_buffer(cmd('a', 10));
    log.add_to_buffer(cmd('b', 10));
    log.add_to_buffer(cmd('c', 50)); // larger than our max capacity, so trim everything (including c)
 
    EXPECT_EQ(log.access_at_index(0), null(Result::Trimmed));
    EXPECT_EQ(log.access_at_index(2), null(Result::Trimmed));
    EXPECT_EQ(log.access_at_index(3), null(Result::NotWritten));
    
    // should still work after full trim
    log.add_to_buffer(cmd('d', 10));
    EXPECT_EQ(log.access_at_index(3), accessed(cmd('d', 10)));
}