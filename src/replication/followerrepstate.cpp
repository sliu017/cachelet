#include "cachelet/replication/followerrepstate.hpp"
#include "cachelet/cache.hpp"
#include "cachelet/resp.hpp"
#include "cachelet/dispatch.hpp"

#include <string>
#include <cstddef>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string_view>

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
        buffer.erase(0, end + 2); // clear the header line from the buffer, account for \r\n which are one char each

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
        // parse the length, which will be on its own line and follow format "$45\r\n"
        std::size_t end = buffer.find("\r\n");
        if(end == std::string::npos){
            return true; // haven't reached end of line yet
        }
        std::string length_string = buffer.substr(0, end);
        buffer.erase(0, end + 2); // erase length line, accounting for \r\n which are one char each

        if(length_string.size() == 0 || length_string[0] != '$'){ // check format is like "$45"
            return false;
        }
        length_string = length_string.substr(1);
        std::size_t length = 0;
        try {
            std::size_t parsed_count = 0;
            long long raw_len = std::stoll(length_string, &parsed_count); // make sure we pass into a signed long long
            if(parsed_count != length_string.size()){
                std::cerr << "error reading snapshot length\n";
                return false;
            }
            if(raw_len < 0){
            std::cerr << "snapshot length format should be of form '$LEN', where LEN is a non-negative integer\n";
                return false;
            }
            length = static_cast<std::size_t>(raw_len);
        } catch (const std::invalid_argument &e){ // not convertible into a long long
            std::cerr << "snapshot length format should be of form '$LEN', where LEN is a non-negative integer\n";
            return false;
        } catch(const std::out_of_range &e){ // doesnt fit into a long long
            std::cerr << "snapshot length format should be of form '$LEN', where LEN is a non-negative integer\n";
            return false;
        }
        // length parsed successfully
        snapshot_length = length;
        status = Status::LoadingSnapshot;
    }
    if(status == Status::LoadingSnapshot){
        if(buffer.size() < snapshot_length){
            return true; // not finished loading all snapshot bytes yet
        }
        std::size_t index = 0; // index into the snapshot
        while(index < snapshot_length){
            resp::ParseResult parse_result = resp::parse(std::string_view(buffer).substr(index));            
                if(parse_result.status == resp::Status::Complete){ 
                // since we have the entire snapshot, incomplete should not occur
                // and should be treated as error
                std::string dispatch_reply = dispatch(cache, parse_result.command);
                if(dispatch_reply[0] == '-'){ // indicates an error
                    return false;
                }
                index += parse_result.bytes_consumed;
            } else {
                return false;
            }
        }
        buffer.erase(0, index);
        status = Status::Streaming;
    }
}