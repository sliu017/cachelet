#pragma once // make sure only compiled once per build

#include <chrono>
#include <functional>
#include <optional>
#include <unordered_map>
#include <string>
#include <vector>

#include "cachelet/eviction_policy.hpp"

namespace Cachelet {
    class Cache {
        public:
        enum class NodeRole { Leader, Follower };

        private:
        struct Entry {
            std::string value;
            std::optional<std::chrono::steady_clock::time_point> expire_time; // Some keys might be set to never expire
        };
        const size_t MAX_ENTRIES;

        // one source of truth for set functions such that we can toggle the (optional) ttl
        std::optional<std::string> set_helper(std::string const &key, std::string const &value, 
            std::optional<std::chrono::steady_clock::duration> const &ttl);

        std::unordered_map<std::string, Entry> key_to_entry;
        EvictionPolicy& policy; // keeps track of policy state, e.g. data structures, pointers, etc

        NodeRole role = NodeRole::Leader; // Defaults as leader for backwards compatibility with previous tests/code

        public:
        Cache(EvictionPolicy& p); // TODO: may want to consider removing this default constructor
        Cache(EvictionPolicy& p, std::size_t max_entries); // constructor specifies the max number of entries it can hold
        std::optional<std::string> set(std::string const &key, std::string const &value);
        std::optional<std::string> set(std::string const &key, std::string const &value, std::chrono::steady_clock::duration const &ttl);
        std::optional<std::string> get(std::string const &key, bool* expired_removed = nullptr);
        bool del(std::string const &key);
        std::size_t size() const;
        
        // perform some callback on every element of the cache (arbitrary order)
        void for_each(const std::function<void (const std::string &key, const std::string &value, 
                        const std::optional<std::chrono::steady_clock::time_point> &expire)> &visit) const;

        [[nodiscard]] std::vector<std::string> set_node_role(NodeRole new_status); // handles both promotion and demotion
        // nodiscard is so that if it returns evicted keys, they are handled (planned to turn into DEL cmds)
        // if not handled, other replicas after this node is promoted will still hold the keys that the new leader does not
        std::vector<std::string> evict_all_over_capacity(); // if this cache gets promoted from follower to leader, its own capacity becomes relevant
        // therefore we should evict until the size of the cache is <= capacity

        NodeRole node_role() const { return role; }
    };
}

