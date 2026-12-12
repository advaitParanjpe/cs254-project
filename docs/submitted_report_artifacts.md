# Artifact evaluation for the submitted CS254A report

These instructions support the submitted four-page report, *Cluster Matrix Units in Vortex: Shared Compute and Dataflow Optimizations*, by Advait Paranjpe and Louis Tran. The submitted PDF is unchanged. Its SHA-256 is `108bd45290300db92876a0ccbf295df3bac9ab97b32c97ce2991f98534fdfca2`.

## Where to find the artifact named in Section IV

Section IV calls the optimized physical-study artifact `CS254A_CMU_physical.zip`. Its contents are now published directly in this public repository on `artifacts/cmu-combined-400mhz`; no separate ZIP download is needed. This changes the delivery location, not the measured source, evidence, or reported results. The two historical commits printed in the report remain unchanged.

For the optimized physical study, use this complete sequence in a separate checkout. The last line is exactly the verification command printed in the submitted PDF:

```sh
git clone https://github.com/advaitParanjpe/cs254-project.git cs254-physical
cd cs254-physical
git checkout 97f425a809eb8d3b3d2bad78fc258839ba009019
python3 cmu_combined_400mhz/verify_results.py
```

Use Python 3.11 or newer and allow several gigabytes of free disk space. This audit does not require EDA tools or submodule initialization. The entry point restores individually compressed large files and invokes the original evidence verifier; it does not change the reference data.

Expected results:

- 2,630 source files match the measured source snapshot.
- All 3,162 evidence file hashes match, and all 33 three-design accounting rows pass.
- The combined configuration's ten timing comparisons and independent power cross-check pass.

To also verify the 476-file compact EDA evidence archive and regenerate all 22 optimized/WGMMA energy rows:

```sh
python3 cmu_combined_400mhz/verify_results.py --eda-evidence
```

The [complete source and evidence](https://github.com/advaitParanjpe/cs254-project/tree/97f425a809eb8d3b3d2bad78fc258839ba009019/docs/results/cmu_combined_400mhz), [full replay instructions](https://github.com/advaitParanjpe/cs254-project/blob/97f425a809eb8d3b3d2bad78fc258839ba009019/docs/results/cmu_combined_400mhz.md), and [reproduce.sh](https://github.com/advaitParanjpe/cs254-project/blob/97f425a809eb8d3b3d2bad78fc258839ba009019/docs/results/cmu_combined_400mhz/reproduce.sh) are public. The measured source revision `02788f36fd44`, its patch, and supplemental source snapshot are preserved. They are already integrated in the checkout above; no bundle import or patch application is needed there.

Full replay requires the recorded tool installations and must run from the repository root. Create `results/` first (`mkdir -p results`), then use a fresh output directory as described in the replay guide. These startup requirements are separate from the successful evidence audit above.

## The other instructions in the submitted report

| Report results | Immutable revision | Instructions |
| --- | --- | --- |
| Figure 3, Table III, and the five-configuration simulation study | `9f77f22dd1c1d80038923b88301eba001a803fc3` | [Optimization workflow](https://github.com/advaitParanjpe/cs254-project/blob/9f77f22dd1c1d80038923b88301eba001a803fc3/docs/proposals/cmu_optimizations.md) and [setup dependencies](https://github.com/advaitParanjpe/cs254-project/blob/9f77f22dd1c1d80038923b88301eba001a803fc3/docs/install_vortex.md) |
| WGMMA comparison | `9f77f22dd1c1d80038923b88301eba001a803fc3` | [WGMMA reproduction](https://github.com/advaitParanjpe/cs254-project/blob/9f77f22dd1c1d80038923b88301eba001a803fc3/docs/proposals/cmu_decode_scaling.md#reproduce-and-audit) |
| Original CMU and WGMMA physical study | `d61388f5e51524d63e4e1bd6347cb7f892ab19a7` | [Original physical reproduction](https://github.com/advaitParanjpe/cs254-project/blob/d61388f5e51524d63e4e1bd6347cb7f892ab19a7/docs/proposals/cmu_physical.md) |
| Optimized physical study and three-design Table IV | `97f425a809eb8d3b3d2bad78fc258839ba009019` | Use the checkout and verification command above. |

The simulation commands printed in Section IV still target `9f77f22dd1c1`; do not substitute the physical-artifact checkout for that simulation revision. Use separate build directories for the five optimization variants as documented. `/path/to/tools-v3.0.1` is a placeholder for a writable absolute toolchain directory.

The recorded simulation result remains 100 numerical passes and 49/50 timing pairs within 5%. The epilogue-only M=1, K=64 case remains a documented 5.400% timing mismatch; all ten combined pairs pass. Verification of archived results and regeneration of their tables are distinct from rerunning simulation or synthesis. The full simulation/synthesis workflow was not rerun for this repository documentation update.

Any repository-linked PDF draft under `docs/reports` on the artifact branch was generated after submission and does not replace the submitted PDF. This guide reconciles its artifact delivery instructions without revising the submitted report.
