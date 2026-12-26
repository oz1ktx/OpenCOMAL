# CP/M 2.2 console command processor

Digital Research's CCP, which shows the `A>` prompt.

| File | Contents |
|---|---|
| `CCP.ASM` | `OS2CCP.ASM` (version 2.2, February 1980) from `cpm2-plm.zip` at http://www.cpm.z80.de/, with two changes: the `title` line is commented out, and the `testing`/`org` conditional is replaced by our address, `E800h`, because `ASM.COM` has neither `TITLE` nor `ELSE` |
| `CCP.BIN` | The assembled code, embedded in `comal-cpm` by CMake |
| `CCP-E700.BIN` | The same code assembled for `E700h`. The bytes that differ from `CCP.BIN` are the high bytes of addresses, so the CCP can be loaded on any page, as `MOVCPM` did. It is moved below RSXs (CP/M 3 resident system extensions), which only see calls from below them |
| `build_ccp.sh` | Rebuilds `CCP.BIN` (or, with a third argument, the CCP for another address) with Digital Research's `ASM.COM`, running on `cpm-run` |

Apart from its address and serial number (zeros), `CCP.BIN` is identical to the CCP in `CPM.SYS` on the CP/M 2.2 disk in `cpm22-b.zip`.
The CTest `cpm_ccp_rebuild` checks that `CCP.BIN` and `CCP-E700.BIN` match `CCP.ASM`.

After a change: `./build_ccp.sh ../../build/libcomal-cpm/cpm-run CCP.BIN` and `./build_ccp.sh ../../build/libcomal-cpm/cpm-run CCP-E700.BIN E700`

License: DRDOS, Inc. (Bryan Sparks) July 2022 grant to "use, distribute, modify… CP/M and its derivatives".
See http://www.cpm.z80.de/license.html
