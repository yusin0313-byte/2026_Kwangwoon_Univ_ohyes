set pagination off
set confirm off
break caf_release
ignore 1 60
commands 1
  silent
  printf "[GDB_POLICY_CACHE_PROFILE] node_hits=%lu node_misses=%lu route_hits=%lu route_misses=%lu invalidations=%lu evictions=%lu xattr_size=%lu xattr_read=%lu parsed_lines=%lu memory_limit=4194304 node_limit=512 route_limit=256\n", (unsigned long)policy_cache_counters.node_hits, (unsigned long)policy_cache_counters.node_misses, (unsigned long)policy_cache_counters.route_hits, (unsigned long)policy_cache_counters.route_misses, (unsigned long)policy_cache_counters.invalidations, (unsigned long)policy_cache_counters.evictions, (unsigned long)policy_cache_counters.xattr_size_lookups, (unsigned long)policy_cache_counters.xattr_value_reads, (unsigned long)policy_cache_counters.parsed_lines
  kill
  quit
end
run
