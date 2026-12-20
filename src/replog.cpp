#include "cachelet/replog.hpp"
#include "cachelet/resp.hpp"

#include <cstddef>
#include <string>
#include <utility>
#include <numeric>

Cachelet::RepLog::RepLog(std::size_t BUFFER_SIZE_PARAM) :
    BUFFER_SIZE(BUFFER_SIZE_PARAM){

}

void Cachelet::RepLog::add_to_buffer(const std::string &command){
    std::string encoded = resp::encode_bulk_string(command);
    buffer.push_back(encoded); 
    current_bytes_used += encoded.size();
    if(current_bytes_used > BUFFER_SIZE){ // if we exceeded our buffer capacity, start trimming from the front until met
        trim();
    }
}

// vector overload
void Cachelet::RepLog::add_to_buffer(const std::vector<std::string> &commands){
    std::string encoded = resp::encode_array(commands);
    buffer.push_back(encoded);
    current_bytes_used += encoded.size();
    if(current_bytes_used > BUFFER_SIZE){
        trim();
    }
}

std::pair<Cachelet::RepLog::AccessResult, std::optional<std::string>>  Cachelet::RepLog::access_at_index(std::size_t index) const {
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