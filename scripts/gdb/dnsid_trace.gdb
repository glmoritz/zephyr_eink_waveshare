# Match DNS queries to replies by id, on one boot (hardware only).
#   hbreak 1  z_impl_zsock_sendto (+3), port 53 only      each query sent
#   hbreak 2  dispatcher_cb (+3, after `entry`)           each reply read
#   watch  1  dns_default_ctx.state                       resolver reconfigured
# Run with scripts/gdb/run_trace.sh.
set pagination off
set confirm off
set remotetimeout 30
set breakpoint auto-hw off
target extended-remote 172.22.0.1:3333
monitor reset halt

define ts
  printf "%9.4f [%s] ", (double)curr_tick/10000.0, _kernel.cpus[0].current->name
end

# Locals in dns_write are optimized out at the send; z_impl_zsock_sendto's
# arguments are reliable just past its `entry`. Only port-53 sends print.
hbreak *((char *)z_impl_zsock_sendto + 3)
condition $bpnum dest_addr != 0 && ((struct net_sockaddr_in *)dest_addr)->sin_port == 0x3500
commands
  silent
  ts
  printf "DNS TX id=%5u qtype=%d sock=%d len=%d -> %d.%d.%d.%d\n", (((unsigned char *)buf)[0] << 8) | ((unsigned char *)buf)[1], ((unsigned char *)buf)[len - 3], sock, len, ((unsigned char *)&((struct net_sockaddr_in *)dest_addr)->sin_addr)[0], ((unsigned char *)&((struct net_sockaddr_in *)dest_addr)->sin_addr)[1], ((unsigned char *)&((struct net_sockaddr_in *)dest_addr)->sin_addr)[2], ((unsigned char *)&((struct net_sockaddr_in *)dest_addr)->sin_addr)[3]
  continue
end

hbreak *((char *)dispatcher_cb + 3)
commands
  silent
  ts
  printf "DNS RX id=%5u sock=%d from %d.%d.%d.%d rcode=%d an=%d | slots %u %u %u\n", (dns_data->data[0] << 8) | dns_data->data[1], sock, ((unsigned char *)&addr->data[2])[0], ((unsigned char *)&addr->data[2])[1], ((unsigned char *)&addr->data[2])[2], ((unsigned char *)&addr->data[2])[3], dns_data->data[3] & 15, dns_data->data[7], dns_default_ctx.queries[0].id, dns_default_ctx.queries[1].id, dns_default_ctx.queries[2].id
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
