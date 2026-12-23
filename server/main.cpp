#include "cachelet/cache.hpp"
#include "cachelet/dispatch.hpp"
#include "cachelet/resp.hpp"
#include "cachelet/aof.hpp"
#include "cachelet/eviction_policy.hpp"
#include "cachelet/replog.hpp"
#include "cachelet/replication/leaderrepstate.hpp"

#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <fcntl.h>

#include <cstdio>
#include <cerrno>
#include <cstring>

#include <iostream>
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <memory>
#include <limits>
#include <optional>

#include <sys/epoll.h>

using namespace Cachelet;

// struct representing a client who has made a connection
struct Client {
    std::string input_buffer; // strings sent from client to server, e.g. input from the server's POV
    std::string output_buffer; // strings that the server sends to client, output from server's POV
    bool remove_after_send = false; // should this client's connection be removed after the server sends output?
        // set to true if it has no more input to offer, or its input has an error
};

namespace {
    
// helper method to convert a string to lowercase
void to_lower_string(std::string &str){
    for(char &c : str){
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); 
    }
}
    

// when we aren't guaranteed to be able to send all the bytes (could have a partial send)
// returns the number of bytes LEFT, except for -1, which indicates a send failure
ssize_t try_send(int client_sock, Client &client){
    ssize_t original_byte_count = client.output_buffer.size();
    while(!client.output_buffer.empty()){
        ssize_t bytes_sent = send(client_sock, client.output_buffer.data(), client.output_buffer.size(), 
        MSG_NOSIGNAL); // Prevents program termination on writing to a closed socket, instead returns an error
        if(bytes_sent > 0){
            original_byte_count -= bytes_sent;
            client.output_buffer.erase(0, bytes_sent);
            continue;
        } else if(bytes_sent == -1){
            if(errno == EAGAIN || errno == EWOULDBLOCK){
            // kernel full, can't send any more. wait for EPOLLOUT signal
                return original_byte_count;
            } else {
                perror("send");
                return -1;
            }
        } else {
            // in theory only reachable when 0 bytes sent? but should never be the case
            // (alr checked for empty buffer, and full buffer -> EAGAIN, so no scenario where this could happen)
            return original_byte_count;
        }
    }
    return 0;
}

// whenever we try to send bytes to the client, pass through this logic
// it attempts to send bytes and responds according to the result, including setting the EPOLLOUT flag
bool handle_send(int epfd, int client_sock, Client &client){
    ssize_t bytes_left = try_send(client_sock, client); // note try_send returns bytes remaining
    epoll_event ev{};
    ev.events = (client.remove_after_send ? 0 : EPOLLIN); // we may or may not mark EPOLLOUT depending on if we have pending output
    // note that for clients we want to close asap (indicated by the flag) we shouldn't waste CPU on trying to read input that will just return early
    ev.data.fd = client_sock;
    
    if(bytes_left == -1){ // failure to send bytes
        return false;
    } else if(bytes_left > 0){
        ev.events |= EPOLLOUT;
        if(epoll_ctl(epfd, EPOLL_CTL_MOD, client_sock, &ev) == -1){
            perror("epoll_ctl");
            return false;
        }
    } else { // all bytes sent! e.g. no bytes remaining
        // remove EPOLLOUT flag since we don't have "pending" sends anymore
        if(epoll_ctl(epfd, EPOLL_CTL_MOD, client_sock, &ev) == -1){
            perror("epoll_ctl");
            return false;
        }
    }
    return true;
}

// Returns false if we encounter a fatal error, incomplete sends are now fine
// Note that false return immediately leads to the client being removed, so if there's any pending output, we should return true
bool serve_client(int client_sock, Client &client, Cache &cache, std::optional<AOF> &aof, LeaderRepState &leader_node){
    if(client.remove_after_send){ // generally indicates a connection that should be closed as soon as we can send its output
        client.input_buffer.clear();
        return true;
    }
    char buf[16384]; // TODO try changing size (now at 16384) for perf - shouldn't need to change as much now
    ssize_t bytes_received = 0;

    while(true){
        bytes_received = recv(client_sock, buf, sizeof(buf), 0); // receive BUFFER_SIZE bytes at once
        if(bytes_received > 0){
            client.input_buffer.append(buf, bytes_received);
        } else if(bytes_received == 0){
            // 0 bytes received so connection should be closed after the output bytes are sent out
            client.remove_after_send = true;
            break;
        } else {
            if(errno == EAGAIN){
                // connection isn't faulty in any way, we just can't receive the bytes currently.
                break;
            }
            perror("recv");
            return false; // need to exit without processing any of the commands already sent
        }
    }

    while(!client.input_buffer.empty()){
        // parse the bytes we just received in the buffer
        resp::ParseResult parse_result = resp::parse(client.input_buffer);
        if(parse_result.status == resp::Status::Complete &&
            parse_result.command.size() > 0){ // Special cases that we catch and handle ourselves without going to dispatch
            std::string cmd_copy = parse_result.command[0];
            to_lower_string(cmd_copy);

            if(cmd_copy == "psync"){
                // PSYNC tells the receiving node that the sending node wants to become a follower
                if(parse_result.command.size() == 3){
                    // Format: PSYNC rep_id offset
                    std::string rep_id = parse_result.command[1]; 
                    // Probably don't need to validate since an incorrect id wont match the id in the leader node anyway
                    long long n; // where n is the offset into the replication log that has already been written
                    std::string n_string = parse_result.command[2];
                    try {
                        std::size_t parsed_count = 0;
                        long long raw_n = std::stoll(n_string, &parsed_count); // make sure we pass into a signed long long
                        if(parsed_count != n_string.size()){
                            std::cerr << "error reading psync offset value\n";
                            return false;
                        }
                        n = raw_n;
                    } catch (const std::invalid_argument &e){ // not convertible into a long long
                        std::cerr << "psync offset should be an integer\n";
                        return false;
                    } catch(const std::out_of_range &e){ // doesnt fit into a long long
                        std::cerr << "psync offset too large, should fit into 64-bit unsigned\n";
                        return false;
                    }
                    std::size_t log_offset = leader_node.get_leader_replication_log().get_log_offset();
                    std::string snapshot = leader_node.generate_snapshot(cache);
                    if(n == -1){
                        n = log_offset;
                        // here, the follower's offset of -1 indicates it wants a full resync
                        // so we note that the follower, after reading the snapshot,
                        // will have reached the end of the contents of the leader's current replication log
                    } else { // TODO later, we will implement custom offset logic, but for now we always keep it at a full resync
                        n = log_offset;
                    }
                    leader_node.set_follower_fd_to_pos(client_sock, n);

                    std::string response = "+FULLRESYNC " +leader_node.get_leader_rep_id() +" " +std::to_string(log_offset) +"\r\n";
                    response += "$" +std::to_string(snapshot.size()) +"\r\n" +snapshot;

                    client.output_buffer.append(response);
                    client.input_buffer.erase(0, parse_result.bytes_consumed);
                    continue; // continues the while(!client.input_buffer.empty()) loop
                } else {
                    std::cerr << "Expected 3 arguments for PSYNC, found " << parse_result.command.size() << '\n';
                    return false;
                }

            }

            // Process other commands here... (note, use cmd_copy, the mutated lowercase copy)
        }
        if(parse_result.status == resp::Status::Error){
            client.output_buffer.append(resp::encode_error("ERR Protocol error: invalid bulk length"));
            client.remove_after_send = true;
            client.input_buffer.clear();
            return true;
        } else if(parse_result.status == resp::Status::Incomplete){
            break; // need to receive more bytes
        } else {
            std::string dispatch_result = Cachelet::dispatch(cache, aof ? &*aof : nullptr,
                 leader_node.get_leader_replication_log(), parse_result.command);
            // add to this client's "pending" output
            client.output_buffer.append(dispatch_result);
            client.input_buffer.erase(0, parse_result.bytes_consumed);
        }
    }

    return true;

}

// put a socket into nonblocking mode while preserving other flags
bool set_nonblocking(int fd){
    int flags = fcntl(fd, F_GETFL, 0);
    if(flags == -1){
        perror("getfl");
        return false;
    }
    flags |= O_NONBLOCK; // preserve other potentially critical flags

    if(fcntl(fd, F_SETFL, flags) == -1){
        perror("setfl");
        return false;
    } else {
        return true;
    }
}

void remove_client(int epollfd, int fd, std::unordered_map<int, Client> &fd_to_client, std::unordered_set<int> &pending_fds, LeaderRepState &leader_node){
    epoll_ctl(epollfd, EPOLL_CTL_DEL, fd, nullptr);
    close(fd);
    fd_to_client.erase(fd);
    pending_fds.erase(fd);
    leader_node.remove_follower_fd(fd);
}

} // namespace

int main(int argc, char* argv[]){
    // parse aof flags, including whether the feature is enabled, the fsync policy, and the filename to write to
    bool aof = false;
    std::string aof_policy_string = "everysec";
    std::optional<Cachelet::AOF::Policy> aof_policy = Cachelet::AOF::Policy::everysec;
    std::string aof_filename = "cachelet.aof"; // file name to be referenced as the AOF log

    // replication log byte limit before it begins trimming from the front
    std::size_t REP_LOG_BUFFER_SIZE = 1024*1024; // 1 MB

    int port = 6379; // default port, we will accept a flag too

    std::size_t max_entries = std::numeric_limits<std::size_t>::max();
    std::size_t rewrite_size = Cachelet::AOF::DEFAULT_MIN_REWRITE_SIZE;
    std::string policy_name = "lru"; // default behavior is LRU

    for(int i = 1; i < argc; i++){
        std::string flag = argv[i];
        if(flag == "--appendonly"){
            if(i + 1 >= argc){
                std::cerr << "--appendonly needs a value! (yes/no)\n";
                return 1;
            }
            std::string flag_value = argv[++i];
            to_lower_string(flag_value);
            if(flag_value == "yes"){
                aof = true;
            } else if(flag_value == "no"){
                aof = false; // we need this additional guard in case someone writes --appendonly yes --appendonly no (latter overrides)
            } else {
                std::cerr << "--appendonly must be either yes or no\n";
                return 1;
            }
        } else if(flag == "--appendfsync"){
            if(i + 1 >= argc){
                std::cerr << "--appendfsync needs a value! (always/everysec/no)\n"; // TODO if ever add more policies, upd here
                return 1;
            }
            aof_policy_string = argv[++i];
            aof_policy = Cachelet::parse_policy(aof_policy_string);
            if(aof_policy == std::nullopt){
                std::cerr << "--appendfsync invalid value, should be always/everysec/no\n";
                return 1;
            }
        } else if(flag == "--appendfilename"){
            if(i + 1 >= argc){
                std::cerr << "--appendfilename needs a value!\n";
                return 1;
            }
            aof_filename = argv[++i];
        } else if(flag == "--port"){
            if(i + 1 >= argc){
                std::cerr << "--port needs a value!\n";
                return 1;
            }
            std::string port_string = argv[++i];
            try {
                std::size_t parsed_count = 0;
                port = std::stoi(port_string, &parsed_count);
                if(parsed_count != port_string.size()){
                    // there was some invalid input following the valid input
                    std::cerr << "error reading --port value\n";
                    return 1;
                }
                if(port <= 0 || port > 65535){
                    std::cerr << "port should be an integer between 1 and 65535 inclusive\n";
                    return 1;
                }
            } catch (const std::invalid_argument &e){ // not convertible into an int
                std::cerr << "port should be an integer between 1 and 65535 inclusive\n";
                return 1;
            } catch (const std::out_of_range &e){ // doesnt fit into an int
                std::cerr << "port should be an integer between 1 and 65535 inclusive\n";
                return 1;
            }
        } else if(flag == "--maxentries"){
            if(i + 1 >= argc){
                std::cerr << "--maxentries needs a value!\n";
                return 1;
            }
            std::string max_entries_string = argv[++i];
            try {
                std::size_t parsed_count = 0;
                long long raw_max_entries = std::stoll(max_entries_string, &parsed_count); // make sure we pass into a signed long long
                if(parsed_count != max_entries_string.size()){
                    std::cerr << "error reading --maxentries value\n";
                    return 1;
                }
                if(raw_max_entries <= 0){
                    std::cerr << "maxentries should be an integer greater than 0\n";
                    return 1;
                }
                max_entries = static_cast<std::size_t>(raw_max_entries);
            } catch (const std::invalid_argument &e){ // not convertible into a long long
                std::cerr << "maxentries should be an integer greater than 0\n";
                return 1;
            } catch(const std::out_of_range &e){ // doesnt fit into a long long
                std::cerr << "maxentries should be an integer greater than 0\n";
                return 1;
            }
        } else if(flag == "--aofrewriteminsize"){
            if(i + 1 >= argc){
                std::cerr << "--aofrewriteminsize needs a value!\n";
                return 1;
            }
            std::string rewrite_size_string = argv[++i];
            try {
                std::size_t parsed_count = 0;
                long long raw_rewrite_size = std::stoll(rewrite_size_string, &parsed_count); // make sure we pass into a signed long long
                if(parsed_count != rewrite_size_string.size()){
                    std::cerr << "error reading --aofrewriteminsize value\n";
                    return 1;
                }
                if(raw_rewrite_size <= 0){
                    std::cerr << "aof rewrite min size should be an integer greater than 0\n";
                    return 1;
                }
                rewrite_size = static_cast<std::size_t>(raw_rewrite_size);
            } catch (const std::invalid_argument &e){ // not convertible into a long long
                std::cerr << "aof rewrite min size should be an integer greater than 0\n";
                return 1;
            } catch(const std::out_of_range &e){ // doesnt fit into a long long
                std::cerr << "aof rewrite min size should be an integer greater than 0\n";
                return 1;
            }
        } else if(flag == "--policy"){
            if(i + 1 >= argc){
                std::cerr << "--policy needs a value!\n";
                return 1;
            }
           policy_name = argv[++i];    
        } else if(flag == "--repl-backlog-size"){
            if(i + 1 >= argc){
                std::cerr << "--repl-backlog-size needs a value!\n";
                return 1;
            }
            std::string rep_log_buffer_size_string = argv[++i];
            try {
                std::size_t parsed_count = 0;
                long long raw_replog_size = std::stoll(rep_log_buffer_size_string, &parsed_count); // make sure we pass into a signed long long
                if(parsed_count != rep_log_buffer_size_string.size()){
                    std::cerr << "error reading --repl-backlog-size value\n";
                    return 1;
                }
                if(raw_replog_size <= 0){
                    std::cerr << "replication log size should be an integer greater than 0\n";
                    return 1;
                }
                REP_LOG_BUFFER_SIZE = static_cast<std::size_t>(raw_replog_size);
            } catch (const std::invalid_argument &e){ // not convertible into a long long
                std::cerr << "replication log size should be an integer greater than 0\n";
                return 1;
            } catch(const std::out_of_range &e){ // doesnt fit into a long long
                std::cerr << "replication log size should be an integer greater than 0\n";
                return 1;
            }
        } else {
            std::cerr << "flag not recognized!\n";
            return 1;
        }
    }

    std::unique_ptr<EvictionPolicy> p; // create policy pointer
    Cachelet::LeaderRepState leader_node(REP_LOG_BUFFER_SIZE); // create leader node with its associated state.

    try {
        // we explicitly reject belady since it's an offline-only policy not to be used in production
        if(policy_name == "belady"){
            throw std::invalid_argument("belady should not be used in a production cache server, it is offline only");
        } else if((policy_name == "s3fifov0" || policy_name == "s3fifo") && max_entries == std::numeric_limits<std::size_t>::max()){
            // s3fifo policies depend on max entries being set, so ensure it's not still the default value (size_t max value)
            throw std::invalid_argument("s3fifo should have a --maxentries set");
        }
        // nullopt is on next accessed times, which is only for belady (used only in simulated runs)
        p = make_policy(policy_name, max_entries, std::nullopt); 
    } catch(const std::invalid_argument &e){ // catches an unrecognized policy name
        std::cerr << e.what() << "\n";
        return 1;
    }
    Cache cache(*p, max_entries);

    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if(sock == -1){
        perror("socket");
        return 1;
    }
    
    // allow reuse of PORT (= 6379, subject to change) immediately after a restart, otherwise system holds it for ~1 min
    int yes_option = 1;
    if(setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &yes_option, sizeof(yes_option)) == -1){
        perror("setsockopt");
        close(sock);
        return 1;
    }

    // for a given port, we listen on every address
    struct sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(port); // use network byte order

    // for connections arriving at PORT, associate them with this socket
    if(bind(sock, (struct sockaddr*)&address, sizeof(address)) == -1){
        perror("bind");
        close(sock);
        return 1;
    }

    // if we have an AOF log in persistent storage, replay and recreate cache state
    std::optional<Cachelet::AOF> aof_log;
    if(aof){
        try {
            Cachelet::replay(aof_filename, cache);
            aof_log.emplace(aof_filename, *aof_policy, rewrite_size);
        } catch(const std::runtime_error &e){
            std::cerr << e.what() << "\n";
            return 1;
        }
    }

    if(listen(sock, SOMAXCONN) == -1){
        perror("listen");
        close(sock);
        return 1;
    }
    if(!set_nonblocking(sock)){
        close(sock);
        return 1;
    }

    std::cout << "Server listening on port " << port << std::endl;

    // create an epoll instance watching a set of file descriptors
    epoll_event ev{};
    int epollfd = epoll_create1(0);
    if(epollfd == -1){
        perror("epoll_create1");
        return 1;
    }
    ev.events = EPOLLIN; // register EPOLLIN to notify when a new connection is ready to be accepted
    ev.data.fd = sock;
    if(epoll_ctl(epollfd, EPOLL_CTL_ADD, sock, &ev) == -1){
        perror("epoll_ctl_add");
        return 1;
    }

    std::unordered_map<int, Client> fd_to_client;
    constexpr std::size_t MAX_EVENTS = 1024; // we will adapt our event vector size to demand, but set a growth ceiling at 1024
    std::vector<epoll_event> events(64); // scratch vector for the kernel to write to, it receives information about ready file descriptors
    std::unordered_set<int> pending_fds; // clients that might have output, ensure we check after flushing to aof
    // need the above set because we no longer immediately send output whenever can, as we must go through the flush step first, THEN output
    while(true){
        int event_count = (epoll_wait(epollfd, events.data(), events.size(), 
        100)); // change from -1 -> 100ms due to the "every second" aof policy, which requires us to periodically run flush() at least every 1s
        if(event_count == -1){
            perror("epoll_wait");
            return 1;
        }

        for(int i = 0; i < event_count; i++){
            int fd = events[i].data.fd;
            uint32_t flags = events[i].events;
            
            if(fd == sock){ // listener ready
                int new_client_sock = accept(sock, nullptr, nullptr); // don't care about the client ip info or port
                if(new_client_sock < 0){
                    perror("accept");
                    continue;
                }
                if(!set_nonblocking(new_client_sock)){
                    close(new_client_sock);
                    continue;
                }

                epoll_event client_ev{};
                client_ev.events = EPOLLIN;
                client_ev.data.fd = new_client_sock;
                if(epoll_ctl(epollfd, EPOLL_CTL_ADD, new_client_sock, &client_ev) == -1){
                    perror("epoll_ctl_add");
                    close(new_client_sock);
                    continue;
                }
                fd_to_client[new_client_sock] = {};
            } else {
                // client ready
                Client &client = fd_to_client[fd];

                // only read if there might be readable information from the socket
                // this includes EPOLLHUP -> a connection hung up, and we handle the logic for that case within this block
                // also includes EPOLLERR -> error handling is also done within this block
                if(flags & (EPOLLIN | EPOLLHUP | EPOLLERR)){
                    if(!serve_client(fd, client, cache, aof_log, leader_node)){
                        // false return = connection closed, remove the fd
                        remove_client(epollfd, fd, fd_to_client, pending_fds, leader_node);
                        continue;
                    }
                    pending_fds.insert(fd);
                }

            }
            if(flags & EPOLLOUT){
                pending_fds.insert(fd);             
            }
        }
        if(aof_log != std::nullopt){
            if(!(aof_log->Cachelet::AOF::flush())){
                std::cerr << "aof write failed\n";
                return 1;
            }
        }

        std::unordered_set<int> failed_fds;

        // send all received writes to the followers of the leader node
        for(const auto &[fd, pos] : leader_node.get_follower_fd_to_pos_map()){
            RepLog &log = leader_node.get_leader_replication_log();
            std::string to_follower;
            for(std::size_t i = pos; i <= log.get_log_offset(); i++){
                std::pair<RepLog::AccessResult, std::optional<std::string>> access = log.access_at_index(i);
                if(access.first == RepLog::AccessResult::Accessed){
                    to_follower += *access.second;
                } else if(access.first == RepLog::AccessResult::Trimmed){
                    // already trimmed the position that the follower is at so the follower should just restart replication
                    // signal this via closing the connection, the follower will see that and understand it should reconnect/resync
                    failed_fds.insert(fd);
                    break;
                } else if(access.first == RepLog::AccessResult::NotWritten){
                    // follower has replicated all and its noted position has moved past the leader's log
                    // then we just set the position the follower has reached to the end of the leader's log
                    leader_node.set_follower_fd_to_pos(fd, log.get_log_offset());
                }
            }
            fd_to_client[fd].output_buffer.append(to_follower);
            pending_fds.insert(fd);
        }

        for(int fd : pending_fds){
            if(fd_to_client.find(fd) != fd_to_client.end()){
                if(!handle_send(epollfd, fd, fd_to_client[fd])){
                    failed_fds.insert(fd);
                }
                // if the conenction has no more input to offer us, AND we've sent everything we need to, it's safe to close
                if(fd_to_client[fd].remove_after_send && fd_to_client[fd].output_buffer.empty()){
                    failed_fds.insert(fd);
                }
            } 
        }
        for(int failed_fd : failed_fds){ // These are clients with active failures, so we must remove the connections entirely
            remove_client(epollfd, failed_fd, fd_to_client, pending_fds, leader_node);
        }
        pending_fds.clear(); // we've dealt with the possible outputs from each of the candidate fds, so clear until next iteration

        if(aof_log && aof_log->should_rewrite()){ // if we've reached a size limit and should rewrite the AOF more compactly
            auto result = aof_log->rewrite(cache);
            if(result == Cachelet::AOF::RewriteResult::failed_fatal){
                std::cerr << "AOF rewrite failed after renaming swap, exiting to avoid losing writes\n";
                // in this case, fd is still referring to an old file that has since been deleted
                // so future writes will be unrecoverable
                return 1;
            } else if(result == Cachelet::AOF::RewriteResult::failed_safe){
                std::cerr << "AOF rewrite failed, keeping existing log\n";
            }
        }

        // double vector size if the number of clients we're taking on is reaching the limits of what events can hold
        if (static_cast<std::size_t>(event_count) == events.size() && events.size() < MAX_EVENTS) {
            events.resize(events.size() * 2);
        }

    }
}
