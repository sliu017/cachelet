#include "cachelet/replication/followerrepstate.hpp"
#include "cachelet/cache.hpp"

#include <string>
#include <cstddef>
#include <iostream>
#include <sstream>
#include <stdexcept>

bool Cachelet::FollowerRepState::receive_from_leader(Cache &cache, const std::string &bytes){
    buffer += bytes; // bytes might be sliced up into chunks that are meaningless on their own, so always examine in context of buffer

    if(status == Status::WaitingHeader){ // haven't received a command at all yet, confirm that first
        // should accept +FULLRESYNC or +CONTINUE (latter for a reconnecting follower)
        std::size_t end = buffer.find("\r\n");
        if(end == std::string::npos){
            return true; // haven't reached end of header
        }
        std::string header = buffer.substr(0, end);
        std::istringstream in(header);
        std::string command, id, pos_string, extra;
        if(!(in >> command >> id >> pos_string) || in >> extra){
            return false; // must be precisely three tokens
        }
        buffer.erase(0, end + 2); // clear the header line from the buffer

        if(!(command == "+FULLRESYNC" || command == "+CONTINUE")){
            return false; // not a recognized command
        }
        if(command == "+FULLRESYNC"){
            std::size_t pos; // ensure pos is an unsigned long
            try {
                std::size_t parsed_count = 0;
                long long raw_pos = std::stoll(pos_string, &parsed_count); // make sure we pass into a signed long long
                if(parsed_count != pos_string.size()){
                    std::cerr << "error reading follower position\n";
                    return false;
                }
                if(raw_pos < 0){
                    std::cerr << "follower position should be a non-negative integer\n";
                    return false;
                }
                pos = static_cast<std::size_t>(raw_pos);
            } catch (const std::invalid_argument &e){ // not convertible into a long long
                std::cerr << "follower position should be a non-negative integer\n";
                return false;
            } catch(const std::out_of_range &e){ // doesnt fit into a long long
                std::cerr << "follower position should be a non-negative integer\n";
                return false;
            }
            // parsing succeeded, set node's variables
            rep_id = id;
            stream_position = pos;
            status = Status::WaitingLength;
        } else if(command == "+CONTINUE"){
            // TODO, reject for now
            return false;
        }
        
    }
    if(status == Status::WaitingLength){

    }
}