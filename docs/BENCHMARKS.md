# Benchmark Results & Methodology (`SPT_Butter v0.31.0`)

All numbers below were measured on an isolated SPT 5.0.x client using deterministic MainPlayer replay tracks with live, unpaused AI (`pause_ai=false`, `block_damage=true`), `100%` identical bot/loot fixtures, and QPC-timed PlayerLoop stage capture (`0` ETW stack-sampling or screen-recording overhead during measurement runs).

---

## Test System Specification

- **CPU**: Intel Core Ultra 7 265K (20 threads)
- **GPU**: NVIDIA GeForce RTX 5080 (16 GB VRAM)
- **RAM**: 64 GB DDR5
- **Game Build**: Escape From Tarkov `1.3.5.48982` / Unity `6000.5.7f1` / SPT `5.0.1`
- **Resolution**: `1920×1080` Windowed (primary table) & `1280×720` Windowed (CPU-bound scaling check)
- **Metric Definitions**:
  - `Avg FPS`: `1000.0 / AVG(dt_ms)` (harmonic frame-time mean)
  - `p50 FPS`: `1000.0 / MEDIAN(dt_ms)`
  - `1% Low` / `0.1% Low`: `1000.0 / AVG(slowest 1% or 0.1% of frames)`
  - `Stall%`: Share of frame time exceeding `1.5×` local 30-frame trimmed baseline and `+5.0 ms`

---

## 1. Full `1920×1080` Live-AI Replay Suite (6 Maps, 18 Full-Length Raids)

| Map (`Bots / Track Length`) | Variant | Frames (`n`) | `Avg FPS` (`mean ms`) | `p50 FPS` | `1% Low` | `0.1% Low` | `Update / PreLate / PostLate (ms)` | `GPU%` | `Stall%` |
|---|---|---:|---:|---:|---:|---:|---|---:|---:|
| **`Streets of Tarkov`** *(32 AI / 83s)* | `NoMod` | 5,720 | `69.0` (`14.494`) | `68.8` | `41.5` | `31.3` | `4.21 / 5.06 / 4.83` | `12.0%` | `0.14%` |
| | `Fidelity` *(Default)* | 9,459 | `114.1 (+65.4%)` (`8.765`) | `110.5` | `64.9` | **`53.7`** | `2.32 / 2.21 / 3.74` | `18.8%` | `0.25%` |
| | **`Balanced60Hz`** | 10,293 | **`124.1 (+79.9%)`** (`8.055`) | **`127.6`** | **`66.2`** | `52.8` | `2.09 / 1.83 / 3.67` | `19.0%` | `0.18%` |
| **`Interchange`** *(32 AI / 68s)* | `NoMod` | 6,321 | `93.1` (`10.743`) | `96.0` | `55.4` | `41.3` | `3.15 / 4.11 / 3.19` | `14.6%` | `0.57%` |
| | `Fidelity` *(Default)* | 10,674 | `157.2 (+68.9%)` (`6.362`) | `164.7` | `83.7` | `62.9` | `1.89 / 1.33 / 2.78` | `23.5%` | `0.36%` |
| | **`Balanced60Hz`** | 11,212 | **`165.1 (+77.3%)`** (`6.056`) | **`173.9`** | **`87.8`** | **`65.0`** | `1.75 / 1.21 / 2.75` | `23.2%` | `0.36%` |
| **`Customs`** *(32 AI / 74s)* | `NoMod` | 5,351 | `72.4` (`13.810`) | `72.7` | `43.3` | `32.8` | `3.57 / 5.45 / 4.42` | `14.9%` | `0.37%` |
| | `Fidelity` *(Default)* | 7,548 | `102.1 (+41.0%)` (`9.792`) | `99.1` | `54.0` | `38.4` | `2.60 / 2.64 / 3.95` | `19.6%` | `0.56%` |
| | **`Balanced60Hz`** | 8,074 | **`109.2 (+50.8%)`** (`9.153`) | **`109.1`** | **`58.5`** | **`42.4`** | `2.22 / 2.42 / 3.98` | `20.8%` | `0.45%` |
| **`Factory`** *(24 AI / 66s)* | `NoMod` | 6,331 | `95.9` (`10.423`) | `90.2` | `51.6` | `22.6` | `2.26 / 4.06 / 3.81` | `18.6%` | `0.41%` |
| | `Fidelity` *(Default)* | 8,353 | `126.7 (+32.1%)` (`7.891`) | `117.7` | `50.5` | `16.8` | `1.87 / 1.89 / 3.57` | `22.7%` | `0.89%` |
| | **`Balanced60Hz`** | 9,910 | **`150.4 (+56.8%)`** (`6.651`) | **`148.2`** | **`80.6`** | **`32.0`** | `1.46 / 1.39 / 3.38` | `25.1%` | `0.36%` |
| **`Labs`** *(24 AI / 106s)* | `NoMod` | 10,322 | `97.5` (`10.259`) | `97.6` | `46.9` | `26.8` | `2.79 / 3.77 / 3.39` | `14.5%` | `0.57%` |
| | `Fidelity` *(Default)* | 12,802 | `120.9 (+24.0%)` (`8.273`) | `125.1` | `51.9` | `28.4` | `2.27 / 2.11 / 3.37` | `18.5%` | `1.53%` |
| | **`Balanced60Hz`** | 14,196 | **`134.1 (+37.5%)`** (`7.460`) | **`136.8`** | **`59.2`** | **`32.2`** | `2.04 / 1.72 / 3.25` | `19.7%` | `1.34%` |
| **`Icebreaker`** *(24 AI / 152s)* | `NoMod` | 18,407 | `121.2` (`8.252`) | `117.0` | `78.8` | `58.7` | `1.81 / 2.53 / 3.67` | `17.9%` | `0.08%` |
| | `Fidelity` *(Default)* | 22,869 | `150.5 (+24.2%)` (`6.643`) | `147.2` | `83.1` | `64.9` | `1.29 / 1.43 / 3.55` | `21.7%` | `0.07%` |
| | **`Balanced60Hz`** | 24,151 | **`159.0 (+31.2%)`** (`6.290`) | **`152.9`** | **`94.3`** | **`67.7`** | `1.28 / 1.24 / 3.41` | `22.3%` | `0.08%` |

- **6-Map Geomean (`Fidelity` Default vs `NoMod`)**: Avg **`+41.5%`** | p50 **`+41.1%`** | 1% Low **`+22.4%`** | 0.1% Low **`+17.7%`**
- **6-Map Geomean (`Balanced60Hz` vs `NoMod`)**: Avg **`+54.5%`** | p50 **`+57.3%`** | 1% Low **`+41.6%`** | 0.1% Low **`+37.4%`**

---

## 2. `1280×720` CPU-Bound Scaling Verification

| Scenario | Variant | Avg FPS | `p50` FPS | `1% Low` | `0.1% Low` | Notes |
|---|---|---:|---:|---:|---:|---|
| **`Interchange` (`32 Bots`, Replay)** | `NoMod` -> **`Fidelity`** | `86.8` -> **`186.1`** | `88.6` -> **`189.2`** | `51.2` -> **`135.8`** | `30.2` -> **`119.9`** | **`+114.4%`** Avg FPS (`5.375 ms`) |
| **`Customs` (`24 Bots`, Replay)** | `NoMod` -> **`Fidelity`** | `82.2` -> **`154.3`** | `84.6` -> **`156.3`** | `47.0` -> **`108.9`** | `31.3` -> **`92.8`** | **`+87.7%`** Avg FPS (`6.483 ms`) |
