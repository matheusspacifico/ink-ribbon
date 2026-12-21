# rom/

Place your own legally dumped ROM here. Everything in this folder except this
file is git-ignored and must stay that way.

| File | Region | Header | SHA-1 |
| --- | --- | --- | --- |
| `baserom.us.rev1.z64` | USA, Rev 1 | `NREE`, CRC `AA18B1A5 07DB6AEB` | `62ec19bead748c12d38f6c5a7ab0831edbd3d44b` |

The ROM must be in big-endian `.z64` format (first bytes `80 37 12 40`),
64 MiB. Run `tools/verify_rom.sh` to check yours.

This project does not provide the ROM and never will. Do not ask for it.
