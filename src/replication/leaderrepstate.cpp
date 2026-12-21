#include "cachelet/replication/leaderrepstate.hpp"
#include "cachelet/replog.hpp"
#include "cachelet/resp.hpp"

#include <string>
#include <cstddef>
#include <random>
#include <chrono>
#include <optional>
#include <vector>

std::string Cachelet::LeaderRepState::generate_replication_id(){ // generate a random string of 32 chars
    const std::string chars = "0123456789"
                              "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                              "abcdefghijklmnopqrstuvwxyz"; // available chars for generation into the ID
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<std::size_t> distr(0, chars.size() - 1);
    std::string id;
    id.reserve(32); // pre allocate memory
    for(std::size_t i = 0; i < 32; i++){
        id += chars[distr(gen)];
    }
    return id;
}

Cachelet::LeaderRepState::LeaderRepState(std::size_t BUFFER_SIZE_PARAM) : replication_log(BUFFER_SIZE_PARAM){
    replication_id = generate_replication_id();
}

// NOTE: this code is identical from aof.cpp / rewrite, therefore if the logic should change, see that file as well
std::string Cachelet::LeaderRepState::generate_snapshot(const Cache &c){
    std::string snapshot;
    c.for_each([&](const std::string &key, const std::string &value, 
    std::optional<std::chrono::steady_clock::time_point> expire){
        if(expire && *expire <= std::chrono::steady_clock::now()){
            return;
        }
        std::vector<std::string> command = {"SET", key, value};
        if(expire){
            // ttl, so calculate PXAT (e.g. the system clock epoch-based time at which this key expires)
            auto time_left = *expire - std::chrono::steady_clock::now();
            auto expire_at = std::chrono::system_clock::now() + time_left;
            auto expire_ms = std::chrono::duration_cast<std::chrono::milliseconds>
            (expire_at.time_since_epoch()).count();
            command.push_back("PXAT");
            command.push_back(std::to_string(expire_ms));
        }
        snapshot += Cachelet::resp::encode_array(command);
    });
    return snapshot;
}