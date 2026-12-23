#pragma once

#include "cachelet/replog.hpp"
#include "cachelet/cache.hpp"

#include <string>
#include <unordered_map>
#include <cstddef>

/**
 * Class representing the state for a leader node that is pertinent to replication. This can be, for instance, the 
 * associated replication log, a node ID, and more TBD.
 */
namespace Cachelet {
    class LeaderRepState {
        private:
        RepLog replication_log; // log of state-changing commands the leader node has received
        std::string replication_id; // will be a randomly gen'd ID that represents some "instance" of the leader node
            // whenever this "instance" is regenerated, e.g. when the node restarts or when failover occurs, we regen ID

        std::unordered_map<int, std::size_t> follower_fd_to_pos;
            // maps each follower's fd to its position in the leader's replog, such that writes past that position
            // have not been sent yet.

        std::string generate_replication_id();

        public:
        explicit LeaderRepState(std::size_t BUFFER_SIZE_PARAM); // constructs with max buffer size
        static std::string generate_snapshot(const Cache &c); // from a cache, generate its aof in encoded byte stream form
        RepLog& get_leader_replication_log(){
            return replication_log;
        }
        const std::string& get_leader_rep_id() const {
            return replication_id;
        }
        std::unordered_map<int, std::size_t> get_follower_fd_to_pos_map() const{
            return follower_fd_to_pos;
        }

        void set_follower_fd_to_pos(int follower_fd, std::size_t pos){
            follower_fd_to_pos[follower_fd] = pos;
        }
        void remove_follower_fd(int fd){
            follower_fd_to_pos.erase(fd);
        }
    };
}