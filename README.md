# qos-utils

qos-utils is a collection of command-line utilities for configuration of
quality-of-service and time-sensitive-networking on microchip switches.

These utilities adds features which at the point of designing/implementing
were not present in the upstream kernel (some have been supported since, others
are still not supported). To use these tools, additional kernel patches are
needed, or a pre-patched Microchip kernel is needed.

We have a strong interest in working with the kernel community to eventually
add upstream support for the features present in this repository.

## Utilities

| Utility  | Description                                        | Standard      |
| -------- | -------------------------------------------------- | --------------|
| fp       | Configuration of Frame Preemption                  | IEEE 802.1Qbu |
| frer     | Configuration og Frame Replication and Elimination | IEEE 802.1CB  |
| psfp     | Configuration of Per-Stream Filtering and Policing | IEEE 802.1Qci |
| qos      | Configuration of Quality Of Service                | IEEE 802.1p   |
| afi      | Hardware frame generation (fast injection / DTI)   | -             |
| napi-cfg | Per NAPI threading, irq deferral and GRO timeout   | -             |


## napi-cfg

napi-cfg configures NAPI instances through the netdev generic netlink family
(queue-get, napi-get, napi-set). Without arguments it applies
`/etc/napi-cfg.conf`:

    $ napi-cfg                                   # apply /etc/napi-cfg.conf
    $ napi-cfg -f FILE                           # apply FILE
    $ napi-cfg eth0                              # show the NAPIs of the queues of eth0
    $ napi-cfg eth0 rx threaded 1                # NAPI of RX queue 0
    $ napi-cfg eth0 'tx*' defer 2 gro 200000     # NAPIs of all TX queues
    $ napi-cfg 'lan*' threaded 1                 # device wide sysfs value

For settings, the command-line form is `napi-cfg DEV [QUEUE] KEY VALUE...`.
Omit `QUEUE` for a device-wide sysfs setting.

KEY is `threaded` (0 or 1), `defer` (napi_defer_hard_irqs) or `gro`
(gro_flush_timeout in ns). DEV is a device name, a shell pattern, or `conduit`
for every DSA conduit. The configuration file has one setting per line in the
same form as the command line, `#` starts a comment. A device is brought up
before its NAPIs are looked up, since netlink only reports the queues of a
running device.

The per NAPI form needs a driver that links its queues to their NAPIs
(`netif_queue_set_napi()`). Settings survive a close and open of the device
only for NAPIs added with `netif_napi_add_config()`.

## How to build

Install build-time dependencies (see CMakeLists.txt)

    $ mkdir build
    $ cd build
    $ cmake ..
    $ make
    $ sudo make install


