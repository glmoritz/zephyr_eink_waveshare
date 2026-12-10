# Is the DNS reply late, or read late? Trace one boot (hardware only).
#   hbreak 1  zsock_received_cb (+3, after `entry`)  a packet lands in a socket
#   hbreak 2  net_socket_service_callback (+3)       the socket-service thread acts on it
#   watch  1  dns_default_ctx.state                  resolver reconfigured
# At each stop: uptime and the thread that was running.
# Run with scripts/gdb/run_trace.sh; on SIGINT: thread table, delete, detach.
set pagination off
set confirm off
set remotetimeout 30
set breakpoint auto-hw off
target extended-remote 172.22.0.1:3333
monitor reset halt

define ts
  printf "%9.4f [%s] ", (double)curr_tick/10000.0, _kernel.cpus[0].current->name
end

hbreak *((char *)zsock_received_cb + 3)
commands
  silent
  ts
  printf "socket rx: proto=%d lport=%d pkt=%p\n", ctx->proto, ((((struct net_sockaddr_in_ptr *)&ctx->local)->sin_port & 0xff) << 8) | (((struct net_sockaddr_in_ptr *)&ctx->local)->sin_port >> 8), pkt
  continue
end

hbreak *((char *)net_socket_service_callback + 3)
commands
  silent
  ts
  printf "socket service dispatch fd=%d\n", pev->event.fd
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
set $t = _kernel.threads
while $t
  printf "%-24s prio=%3d state=0x%02x\n", $t->name, $t->base.prio, $t->base.thread_state
  set $t = $t->next_thread
end
detach
quit
