# network/

| Sample | Validates | Status |
|---|---|---|
| `hello-ppu-http` | `cellHttp` module-load validation: load `CELL_SYSMODULE_NET` + `CELL_SYSMODULE_HTTP`, print load / release return codes |  |
| `hello-ppu-libnet` | `cellLibnet` module-load validation: load `CELL_SYSMODULE_NET` via the nidgen stub archive, print return codes |  |
| `hello-ppu-netif` | POSIX interface queries (`net/if.h`, `ifaddrs.h`, `sys/ioctl.h`): `getifaddrs`, `if_nameindex`, the `SIOCGIF*` ioctls against netctl, `FIONBIO` and `FIONREAD` over loopback | RPCS3: NETIF_OK |
| `hello-ppu-netctl` | `cellNetCtl` module-load validation: load `CELL_SYSMODULE_NETCTL`, print the load return code |  |
| `hello-ppu-np` | `cellNp` module-load validation: load `CELL_SYSMODULE_NP`, print the load return code |  |
| `hello-ppu-np-clans` | `cellNpClans` module-load validation: load `CELL_SYSMODULE_CLANS`, print the load return code |  |
| `hello-ppu-np-commerce2` | `cellNpCommerce2` module-load validation: load `CELL_SYSMODULE_COMMERCE2`, print the load return code |  |
| `hello-ppu-np-sns` | `cellNpSns` module-load validation: load `CELL_SYSMODULE_SNS`, print the load return code |  |
| `hello-ppu-np-trophy` | `cellNpTrophy` module-load validation: load `CELL_SYSMODULE_TROPHY`, print the load return code |  |
| `hello-ppu-np-tus` | `cellNpTus` module-load validation: load `CELL_SYSMODULE_TUS`, print the load return code |  |
| `hello-ppu-np-util` | `cellNpUtil` module-load validation: load `CELL_SYSMODULE_NP` + the `cellNpUtil` surface, print return codes |  |
| `hello-ppu-np2` | `cellNp2` module-load validation: load `CELL_SYSMODULE_NP2` (`<cell/np/np2.h>`), print the load return code |  |
| `hello-ppu-rudp` | `cellRudp` raw-datagram surface validation: load `CELL_SYSMODULE_RUDP`, exercise the socket-API entry points |  |
| `hello-ppu-ssl` | `ssl` module-load validation: load `CELL_SYSMODULE_SSL`, exercise the certificate / handshake surface |  |
