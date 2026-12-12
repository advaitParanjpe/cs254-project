# CS254A final report

[Read the four-page PDF](CS254A_Final_Report.pdf). The self-contained [LaTeX source](CS254A_Final_Report.tex) includes the figures and tables and can be compiled with pdfLaTeX or Tectonic.

Section IV pins optimized physical-study source and evidence to commit `41b68c0ecfc5a3de265f0410d6395724f8ac4383`. No separate ZIP is required. See [repository verification and reproduction](../results/cmu_combined_400mhz.md).

Verified on December 11, 2026 from a fresh local clone of the artifact commit:

- All 2,630 source hashes match the measured source snapshot.
- All 3,162 evidence hashes and 33-row accounting checks pass.
- The 476-file EDA evidence archive passes verification and all 22 energy rows regenerate.
- The PDF has four pages, its links were checked, and every page was visually inspected.

The full simulation/synthesis workflow was not rerun during this publication check. The archived numerical and timing limitations remain disclosed in the report.
