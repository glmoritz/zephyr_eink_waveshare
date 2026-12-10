# The resolver's verdict on each DNS reply, and what LLSS gets (hardware only).
#   hbreak 1  dns_dispatcher_svc_handler, right after `ret = dispatcher->cb(...)`
#             (dns_dispatch is inlined; a10 = ret, a5 = dns_data). The address
#             is build-specific: re-find it with
#             `disassemble /s dns_dispatcher_svc_handler` (the callx8 with a14=a5).
#   hbreak 2  llss_client.c dns_result_cb (+3, after `entry`)
#   watch  1  dns_default_ctx.state
set pagination off
set confirm off
set remotetimeout 30
set breakpoint auto-hw off
target extended-remote 172.22.0.1:3333
monitor reset halt

define ts
  printf "%9.4f [%s] ", (double)curr_tick/10000.0, _kernel.cpus[0].current->name
end

hbreak *0x42056f15
commands
  silent
  ts
  printf "DNS reply id=%5u an=%d -> dispatcher_cb ret=%d  | slots %u %u %u\n", (((struct net_buf *)$a5)->data[0] << 8) | ((struct net_buf *)$a5)->data[1], ((struct net_buf *)$a5)->data[7], (int)$a10, dns_default_ctx.queries[0].id, dns_default_ctx.queries[1].id, dns_default_ctx.queries[2].id
  continue
end

hbreak *((char *)'llss_client.c'::dns_result_cb + 3)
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
  printf "DNS ctx state -> %d\n", dns_default_ctx.state
  continue
end

continue

printf "\n===== post-mortem at "
ts
printf "\n"
delete
print _net_if_list_start[0].stats.dns
detach
quit
