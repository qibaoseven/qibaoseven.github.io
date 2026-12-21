# RevAI — full-parasitic ±100% extreme-corner robust trim

- C16/C17 (NFC C0): 220 pF 1% C0G (was 200 pF)
- C24/C25 (NFC series): 50 pF 1% C0G (was 43 pF)
- C32/C33: 270 pF 1% C0G (unchanged)
- R25/R26: 0.806 Ω 1% (unchanged)
- Tuning bank 0–63.5 pF / 0.5 pF step; default 24.5 pF = C39/C45 16 pF + C40/C46 8 pF + C44/C50 0.5 pF.
- DNP default: C37/C38 32 pF, C41/C47 4 pF, C42/C48 2 pF, C43/C49 1 pF.

Simulation includes PCB-extracted coil Cp (inner overlap 1.866 pF + self 0.728 pF + pad/near 0.6 pF = 3.193 pF), real matched-net trace R/L (1 oz all layers assumed), MLCC ESR/ESL, ferrite DCR/Cp, resistor ESL/Cp. All parasitic terms swept 0–200% (±100%); main tolerances retained (etch ±26%, dielectric ±4.5%, height ±13%, Re ±65%, Ra ±26%, C/R ±1.3%).

Result: 16384/16384 full corners strict pass; 10k random MC 100%; R 50.04–79.99 Ω, Q 25.29–34.89, max phase 13.00°; required trim 0–51 pF (bank 0–63.5 pF). Nominal default 24.5 pF: R 65.58 Ω, Q 29.34, phase 1.97°.
