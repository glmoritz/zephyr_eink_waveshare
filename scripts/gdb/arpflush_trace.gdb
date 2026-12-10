# Packets parked behind ARP: what destination MAC do they leave with?
#   hbreak 1  net_arp_update, at the callx8 of net_if_l2(iface)->send(iface, pkt)
#             (arp.c:764; a11 = pkt): lladdr_dst and the first bytes of the packet
#   hbreak 2  right after it: a10 = ret (<0 means the packet was dropped silently)
#   watch  1  dns_default_ctx.state (time reference: DHCP DNS servers applied)
# Addresses are build-specific: `disassemble /s net_arp_update` and look for
# line 764.
set pagination off
set confirm off
set remotetimeout 30
set breakpoint auto-hw off
target extended-remote 172.22.0.1:3333
monitor reset halt

define ts
  printf "%9.4f [%s] ", (double)curr_tick/10000.0, _kernel.cpus[0].current->name
end

hbreak *0x4203ec28
commands
  silent
  set $p = (struct net_pkt *)$a11
  ts
  printf "ARP flush pkt=%p lladdr_dst(len %d)=%02x:%02x:%02x:%02x:%02x:%02x  data[0..5]=%02x %02x %02x %02x %02x %02x  ARP entry eth=%02x:%02x:%02x:%02x:%02x:%02x\n", $p, $p->lladdr_dst.len, $p->lladdr_dst.addr[0], $p->lladdr_dst.addr[1], $p->lladdr_dst.addr[2], $p->lladdr_dst.addr[3], $p->lladdr_dst.addr[4], $p->lladdr_dst.addr[5], $p->frags->data[0], $p->frags->data[1], $p->frags->data[2], $p->frags->data[3], $p->frags->data[4], $p->frags->data[5], arp_entries[0].eth.addr[0], arp_entries[0].eth.addr[1], arp_entries[0].eth.addr[2], arp_entries[0].eth.addr[3], arp_entries[0].eth.addr[4], arp_entries[0].eth.addr[5]
  continue
end

hbreak *0x4203ec2b
commands
  silent
  ts
  printf "ARP flush send ret=%d\n", (int)$a10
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
print/x arp_entries
detach
quit
