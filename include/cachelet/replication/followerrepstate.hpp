#pragma once

#include <cstddef>
#include <string>
#include "cachelet/cache.hpp"

namespace Cachelet {
    class FollowerRepState {
        public:
        enum class Status { WaitingHeader, WaitingLength, LoadingSnapshot, Streaming };
            // is the node waiting to receive the header, waiting to get the byte stream length, 
            // loading the snapshot's writes, or streaming from the leader?

        std::string get_rep_id() const{
            return rep_id;
        }

        std::size_t get_stream_position() const{
            return stream_position;
        }

        Status get_status() const{
            return status;
        }

        bool receive_from_leader(Cache &cache, const std::string &bytes); // whenever the follower receives anything from leader,
            // go through this function. this encompasses full resync from a snapshot, receiving streamed writes, etc

        private:
        std::string rep_id; // match our id against the leader we're replicating, off sync indicates the leader restarted
        std::size_t stream_position = 0; // in case connection fails, helps keep track of to what point the follower had caught up
        std::string buffer; // keeps writes from the snapshot and stream until we've received everything promised by...
        std::size_t snapshot_length = 0; // promises a certain number of bytes in the snapshot
        Status status = Status::WaitingHeader; // indicates the node's "caught-up" status

    };
}