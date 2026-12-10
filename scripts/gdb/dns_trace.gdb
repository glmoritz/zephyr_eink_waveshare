# Why does the first DNS query after DHCP get no answer? Trace one boot.
#
# The ESP32-S3 has 2 hardware breakpoints and 2 watchpoints per core. Code
# runs from flash, so anything beyond that would be an OpenOCD "flash
# breakpoint" (rewritten flash sectors, re-inserted at every stop): slow and
# it distorts the timing being measured. This script stays within hardware:
#   hbreak 1  dispatcher_cb                 (each reply: header, sender, queries in flight)
#   hbreak 2  llss_client.c:dns_result_cb   (what the app receives)
#   watch  1  dns_default_ctx.state         (resolver reconfigured)
# (First pass, 2026-12-10, used arp_entry_cleanup / dns_dispatcher_svc_handler /
# arp_pending_entries.head: ARP resolved at once and replies did arrive.
# Second pass: the context was ACTIVE for every reply.)
# Each stop prints the uptime and continues. The run is ended from outside
# with SIGINT (scripts/gdb/run_trace.sh); then one halt dumps the ARP table,
# the DNS context and the network counters, deletes everything and detaches.
set pagination off
set confirm off
set remotetimeout 30
set breakpoint auto-hw off
set can-use-hw-watchpoints 1
target extended-remote 172.22.0.1:3333
monitor reset halt

# Uptime from the kernel's tick counter (CONFIG_SYS_CLOCK_TICKS_PER_SEC=10000).
define ts
  printf "%9.4f ", (double)curr_tick/10000.0
end

# Every DNS reply as it enters the resolver: raw header + sender, next to
# the ids of the queries in flight. (dns_read/dns_validate_msg are inlined
# into dispatcher_cb, so the verdict is read from what the app gets below.)
hbreak dispatcher_cb
commands
  silent
  ts
  printf "DNS reply from %d.%d.%d.%d len=%d id=0x%02x%02x flags=0x%02x%02x qd=%d an=%d | in flight: %d %d %d\n", ((unsigned char*)&addr->data[2])[0], ((unsigned char*)&addr->data[2])[1], ((unsigned char*)&addr->data[2])[2], ((unsigned char*)&addr->data[2])[3], len, dns_data->data[0], dns_data->data[1], dns_data->data[2], dns_data->data[3], dns_data->data[5], dns_data->data[7], my_ctx->resolve_ctx->queries[0].id, my_ctx->resolve_ctx->queries[1].id, my_ctx->resolve_ctx->queries[2].id
  continue
end

# What LLSS's resolve actually receives.
hbreak llss_client.c:dns_result_cb
commands
  silent
  ts
  printf "llss dns_result_cb status=%d info=%p count=%d\n", status, info, ((struct llss_dns_state *)user_data)->count
  continue
end

watch -l dns_default_ctx.state
commands
  silent
  ts
  printf "DNS ctx state -> %d (1=ACTIVE 2=DEACTIVATING 3=INACTIVE)\n", dns_default_ctx.state
  continue
end

info breakpoints
continue

# --- after SIGINT ---
printf "\n===== post-mortem at "
ts
printf "\n"
delete
print/x arp_entries[1].eth
print dns_default_ctx.queries
print _net_if_list_start[0].if_dev->l2
print _net_if_list_start[0].stats.dns
print _net_if_list_start[0].stats.udp
print _net_if_list_start[0].stats.ipv4
print _net_if_list_start[0].stats.bytes
print _net_if_list_start[0].stats.processing_error
print _net_if_list_start[1].stats.dns
print _net_if_list_start[1].stats.ipv4
detach
quit
