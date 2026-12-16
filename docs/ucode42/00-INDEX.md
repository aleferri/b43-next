# d11ucode42 dossier: index

What has been understood and checked about the D11 PSM microcode (corerev
42, the AC-PHY BCM4352/4360 family) extracted from four proprietary
Broadcom `wl` drivers, cross-checked against
[aleferri/b43-ac-wip](https://github.com/aleferri/b43-ac-wip) (reverse
engineering from real hardware traces) and
[OpenFWWF](https://github.com/fullstory/openfwwf) (free microcode for
corerev 5, which runs on real hardware).

Confidence convention: **CONFIRMED** (checked against source or data),
**HIGH CONFIDENCE** (checked empirically against real traces), **MODEL**
(a declared modelling choice, not a known semantic), **HYPOTHESIS** (a
plausible reading, not checked), **OPEN**. Where nothing is said, a
statement is CONFIRMED. The numbers were produced with b43-tools'
interpreter before its branch `vchip`; they have not been measured again
on it.

| file | contents |
|---|---|
| `01-OVERVIEW.md` | the four files, the chip, the reference projects |
| `02-EXTRACTION.md` | formats of ucode42, initvals42, bsinitvals42 |
| `03-FILE-COMPARISON.md` | how alike the four files are, ucode and initvals |
| `05-SHM-SPR-MAP.md` | addressing, known and unknown addresses, SPRs, offset registers |
| `06-DATAFLOW.md` | SHM→SHM chains inside the microcode |
| `07-SUBSYSTEMS.md` | CAC/DFS, the "AMPDU" block, suspend, boot, TBTT and beacon, PHY TX error, TX core selection |
| `10-OPEN-QUESTIONS.md` | what we do not know |
| `11-TIMETABLE.md` | host↔ucode delays in PSM instructions, TSF and PSM clock, beacon |
| `spr_shm_reference.md` | SHM/SPR tables and correlation with the traces |
| `dataflow_chains.md` | table of the dataflow chains |

## Tools

[aleferri/b43-tools](https://github.com/aleferri/b43-tools/tree/vchip),
branch `vchip`:

- `disassembler/`, `assembler/`: the listings here use its mnemonics,
  where `jand` (0x041) jumps if A & B is nonzero and `jnand` (0x040) if it
  is zero, the opposite of upstream b43-tools;
- `interpreter/README.md`: the decoder and its validation on these blobs,
  the semantics of each instruction with its source, `lockstep.py`,
  `condfuzz.py` and the hardware model;
- `interpreter/STATUS.md`: the boot and the beacons of every corerev's
  ucode, 784.2 and D6220's included.
