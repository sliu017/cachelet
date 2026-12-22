#pragma once

#include <deque>
#include <string>
#include <vector>
#include <cstddef>
#include <optional>
#include <utility>
/**
 * Replication log. As the leader receives write commands, it should pass them on as a stream to all of its followers.
 * A different piece of functionality will handle actually sending the stream, this class is simply the format.
 * The log is capped by byte length as to not exhaust memory. When the max length is reached, 
 * cut off commands at the beginning first.
 */
namespace Cachelet {
    class RepLog {
        // Must keep its commands indexed so that replicas know at what point in the log they have reached
        public:
        explicit RepLog(std::size_t BUFFER_SIZE_PARAM); // construct with max buffer size parameter
        void add_to_buffer(const std::vector<std::string> &commands); // add a vector of commands to the buffer

        enum class AccessResult {Trimmed, // e.g. index < total_trimmed, we have already trimmed that value
                                 Accessed, // index is valid and we can send the string there back
                                 NotWritten}; // e.g. index is at a position not yet written to, so our replica is caught up
        std::pair<AccessResult, std::optional<std::string>> access_at_index(std::size_t index) const; 
            // handles accesses w.r.t the possibility that we've trimmed and shifted indices

        std::size_t get_log_offset() const { // returns the current position of the log
            return total_trimmed + buffer.size(); // beginning of untrimmed content + the actual number of commands held
        }

        private:
        std::deque<std::string> buffer; // use a deque as it offers trimming from front and index-based lookups in O(1), need both ops
        std::size_t BUFFER_SIZE; // keep current_bytes_used <= this number of bytes
        std::size_t current_bytes_used = 0; // buffer's number of bytes held

        std::size_t total_trimmed = 0; // our indices will shift when we perform trims, so use this count as an offset
        // ex: command "400" is previously at index 400. but we trim first 200, then "400" is now at [200]. 
        // a client that has replicated N commands should then access [N - total_trimmed] = [N-200] for where it previously left off

        void trim(); // remove commands from the front (e.g. oldest) until size <= BUFFER_SIZE
        
    };
}