#include "cachelet/replog.hpp"

#include <cstddef>
#include <string>
#include <utility>

Cachelet::RepLog::RepLog(std::size_t BUFFER_SIZE_PARAM) :
    BUFFER_SIZE(BUFFER_SIZE_PARAM){

}

void Cachelet::RepLog::add_to_buffer(const std::string &command){
    buffer.push_back(command);
    current_bytes_used += command.size();
    if(current_bytes_used > BUFFER_SIZE){
        trim();
    }
}

std::pair<Cachelet::RepLog::AccessResult, std::optional<std::string>> const Cachelet::RepLog::access_at_index(std::size_t index){
    if(index < total_trimmed){
        return std::pair{Cachelet::RepLog::AccessResult::Trimmed, std::nullopt};
    } else if((index - total_trimmed) >= buffer.size()){
        return std::pair{Cachelet::RepLog::AccessResult::NotWritten, std::nullopt};
    } else {
        return std::pair{Cachelet::RepLog::AccessResult::Accessed, buffer[index - total_trimmed]};
    }
} 

void Cachelet::RepLog::trim(){
    while(current_bytes_used > BUFFER_SIZE){
        const std::string &popped = buffer.front();
        current_bytes_used -= popped.size();
        buffer.pop_front();
        total_trimmed++;
    }
}