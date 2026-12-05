# Installation

## Requirements

- FreeSWITCH 1.10+ built from source with development files (`freeswitch.pc` discoverable by
  `pkg-config`; the Makefile looks in `/usr/local/freeswitch/lib/pkgconfig`).
- `libhiredis-dev` (Redis client, used by the optional SRVCC-eligibility policy).
- `gcc`, `make`, `libtool`, `pkg-config`.
- Optional: a Redis server (only when `redis-host` is configured), `sipp`, `valgrind` (tests).

```bash
sudo apt-get install -y build-essential libtool pkg-config libhiredis-dev
```

## Build and install

```bash
make
sudo make install     # installs mod_atcf into the FreeSWITCH modules directory
```

If FreeSWITCH is installed elsewhere, override the pkg-config path:

```bash
make PKG_CONFIG_PATH=/opt/freeswitch/lib/pkgconfig
```

## Enable

1. Load the module in `modules.conf.xml`:

   ```xml
   <load module="mod_atcf"/>
   ```

2. Create `conf/autoload_configs/atcf.conf.xml` (see [CONFIGURATION.md](CONFIGURATION.md)).
3. Route every INVITE arriving on the access-facing SIP profile to the module:

   ```xml
   <extension name="atcf">
     <condition field="destination_number" expression="^.*$">
       <action application="atcf_inbound"/>
     </condition>
   </extension>
   ```

4. Define the sofia gateway named by `network-gateway` (the fixed network-facing leg toward the
   S-CSCF / IMS core).
5. Verify:

   ```bash
   fs_cli -x "atcf status"
   ```

## Upgrading

`atcf reload` re-parses `atcf.conf`; an invalid file is rejected and the running configuration
is kept. `redis-host` / `redis-port` are read once at load, so changing them requires a module
reload or FreeSWITCH restart.
