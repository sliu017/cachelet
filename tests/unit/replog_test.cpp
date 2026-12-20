#include <gtest/gtest.h>
#include "cachelet/replog.hpp"
#include "cachelet/resp.hpp"

#include <string>
#include <cstddef>
#include <utility>
#include <optional>
#include <vector>

using Cachelet::RepLog;
using Result = Cachelet::RepLog::AccessResult;

namespace {
    std::vector<std::string> cmd(char c, std::size_t len){ // now a vector, since we now insert formatted commands rather than single strings
        return {std::string(len, c)};
        // the formatted string (called in log.add_to_buffer)
        /**
         * *1\r\n | 4 bytes
         * $10\r\n | digits(len) + 3
         * aaaaaaaaaa | len
         * \r\n | 2
         * total: len + digits(len) + 9
         */
    }

    std::pair<Result, std::optional<std::string>> accessed(const std::vector<std::string> &command){
        return {Result::Accessed, Cachelet::resp::encode_array(command)};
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
    RepLog log(200);
    log.add_to_buffer(cmd('0', 30));
    log.add_to_buffer(cmd('1', 30));
    log.add_to_buffer(cmd('2', 10));
    EXPECT_EQ(log.access_at_index(0), accessed(cmd('0', 30)));
    EXPECT_EQ(log.access_at_index(2), accessed(cmd('2', 10)));
    EXPECT_EQ(log.access_at_index(3), null(Result::NotWritten));
}

TEST(RepLogTest, TrimThenAccess){
    RepLog log(63); // 10 + 2 + 9 = 21 bytes for each command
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
    RepLog log(63);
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
    RepLog log(63);
    log.add_to_buffer(cmd('a', 10));
    log.add_to_buffer(cmd('b', 10));
    log.add_to_buffer(cmd('c', 100)); // larger than our max capacity, so trim everything (including c)

    EXPECT_EQ(log.access_at_index(0), null(Result::Trimmed));
    EXPECT_EQ(log.access_at_index(2), null(Result::Trimmed));
    EXPECT_EQ(log.access_at_index(3), null(Result::NotWritten));

    // should still work after full trim
    log.add_to_buffer(cmd('d', 10));
    EXPECT_EQ(log.access_at_index(3), accessed(cmd('d', 10)));
}