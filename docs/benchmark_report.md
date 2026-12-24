# Cognitive SRE RCA Engine — Benchmark Report

- **Generated (UTC):** `2026-12-22T11:25:25Z`
- **Mode:** `live`
- **Suites Evaluated:** `synthetic, re3_ob`

## 1. Suite Summary Metrics

| Suite | N | Top-1 Accuracy | Verified Rate | Mean Citation Precision | Zero Hallucination | Retry Rate | Avg Compression | p50 Latency | p95 Latency | Avg Tool Calls | Avg Tokens | Avg Cost (USD) | Total Cost (USD) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `synthetic` | 5 | 5/5 (100.0%) | 5/5 (100.0%) | 1.000 | 100.0% | 100.0% | 86.5x (1227 -> 14.2) | 45.02s | 50.85s | 6.00 (max 6) | 57281 | $0.01080 | $0.05400 |
| `re3_ob` | 30 | 27/30 (90.0%) | 27/30 (90.0%) | 0.900 | 100.0% | 80.0% | 67.8x (1800 -> 32.4) | 42.45s | 55.70s | 6.00 (max 6) | 62998 | $0.01136 | $0.34066 |

## 2. Breakdown by Fault Type

### `synthetic`

| Fault Type | N | Top-1 Accuracy | Verified Rate | Mean Citation Precision | Avg Cost (USD) |
|---|---:|---:|---:|---:|---:|
| `bad_config_deploy` | 1 | 1/1 (100.0%) | 100.0% | 1.000 | $0.01118 |
| `cascading_grpc_timeout` | 1 | 1/1 (100.0%) | 100.0% | 1.000 | $0.01175 |
| `db_connection_pool_exhaustion` | 1 | 1/1 (100.0%) | 100.0% | 1.000 | $0.01308 |
| `oomkill_memory_leak` | 1 | 1/1 (100.0%) | 100.0% | 1.000 | $0.01047 |
| `telecom_packet_loss_degradation` | 1 | 1/1 (100.0%) | 100.0% | 1.000 | $0.00751 |

### `re3_ob`

| Fault Type | N | Top-1 Accuracy | Verified Rate | Mean Citation Precision | Avg Cost (USD) |
|---|---:|---:|---:|---:|---:|
| `f1` | 9 | 8/9 (88.9%) | 88.9% | 0.889 | $0.01213 |
| `f2` | 3 | 3/3 (100.0%) | 100.0% | 1.000 | $0.01143 |
| `f3` | 6 | 6/6 (100.0%) | 100.0% | 1.000 | $0.01024 |
| `f4` | 6 | 6/6 (100.0%) | 100.0% | 1.000 | $0.01065 |
| `f5` | 6 | 4/6 (66.7%) | 66.7% | 0.667 | $0.01198 |

## 3. Per-Incident Results

| Suite | Incident ID | Fault Type | Ground Truth | Predicted | Top-1 | Verified | Precision | Calls | Retries | Logs -> Clusters | Latency | Tokens | Cost (USD) |
|---|---|---|---|---|---:|---:|---:|---:|---:|---|---:|---:|---:|
| `synthetic` | `inc_syn_01_db_pool_exhaustion` | `db_connection_pool_exhaustion` | `order-service` | `order-service` | PASS | PASS | 1.000 | 6 | 1 | 1260 -> 14 | 50.91s | 70273 | $0.01308 |
| `synthetic` | `inc_syn_02_cascading_grpc_timeout` | `cascading_grpc_timeout` | `inventory-service` | `inventory-service` | PASS | PASS | 1.000 | 6 | 1 | 1240 -> 14 | 42.75s | 65250 | $0.01175 |
| `synthetic` | `inc_syn_03_oomkill_memory_leak` | `oomkill_memory_leak` | `payment-service` | `payment-service` | PASS | PASS | 1.000 | 6 | 1 | 1153 -> 15 | 45.02s | 55595 | $0.01047 |
| `synthetic` | `inc_syn_04_bad_config_deploy` | `bad_config_deploy` | `auth-service` | `auth-service` | PASS | PASS | 1.000 | 6 | 1 | 1260 -> 14 | 50.62s | 57293 | $0.01118 |
| `synthetic` | `inc_syn_05_telecom_packet_loss` | `telecom_packet_loss_degradation` | `edge-proxy` | `edge-proxy` | PASS | PASS | 1.000 | 6 | 1 | 1220 -> 14 | 31.84s | 37993 | $0.00751 |
| `re3_ob` | `inc_re3ob_adservice_f3_1` | `f3` | `adservice` | `adservice` | PASS | PASS | 1.000 | 6 | 1 | 1800 -> 35 | 42.19s | 62347 | $0.01130 |
| `re3_ob` | `inc_re3ob_adservice_f3_2` | `f3` | `adservice` | `adservice` | PASS | PASS | 1.000 | 6 | 1 | 1800 -> 37 | 45.49s | 57786 | $0.01060 |
| `re3_ob` | `inc_re3ob_adservice_f3_3` | `f3` | `adservice` | `adservice` | PASS | PASS | 1.000 | 6 | 0 | 1800 -> 30 | 29.28s | 47451 | $0.00809 |
| `re3_ob` | `inc_re3ob_adservice_f4_1` | `f4` | `adservice` | `adservice` | PASS | PASS | 1.000 | 6 | 1 | 1800 -> 7 | 39.87s | 53983 | $0.01002 |
| `re3_ob` | `inc_re3ob_adservice_f4_2` | `f4` | `adservice` | `adservice` | PASS | PASS | 1.000 | 6 | 1 | 1800 -> 9 | 45.58s | 68394 | $0.01238 |
| `re3_ob` | `inc_re3ob_adservice_f4_3` | `f4` | `adservice` | `adservice` | PASS | PASS | 1.000 | 6 | 1 | 1800 -> 10 | 51.40s | 58819 | $0.01093 |
| `re3_ob` | `inc_re3ob_adservice_f5_1` | `f5` | `adservice` | `unknown` | MISS | FAIL | 0.000 | 6 | 0 | 1800 -> 39 | 33.42s | 64715 | $0.01120 |
| `re3_ob` | `inc_re3ob_adservice_f5_2` | `f5` | `adservice` | `unknown` | MISS | FAIL | 0.000 | 6 | 0 | 1800 -> 38 | 35.33s | 66900 | $0.01160 |
| `re3_ob` | `inc_re3ob_adservice_f5_3` | `f5` | `adservice` | `adservice` | PASS | PASS | 1.000 | 6 | 1 | 1800 -> 39 | 45.48s | 77156 | $0.01387 |
| `re3_ob` | `inc_re3ob_cartservice_f1_1` | `f1` | `cartservice` | `cartservice` | PASS | PASS | 1.000 | 6 | 0 | 1800 -> 36 | 32.59s | 69362 | $0.01183 |
| `re3_ob` | `inc_re3ob_cartservice_f1_2` | `f1` | `cartservice` | `cartservice` | PASS | PASS | 1.000 | 6 | 1 | 1800 -> 35 | 56.74s | 78980 | $0.01391 |
| `re3_ob` | `inc_re3ob_cartservice_f1_3` | `f1` | `cartservice` | `cartservice` | PASS | PASS | 1.000 | 6 | 1 | 1800 -> 35 | 46.73s | 78450 | $0.01405 |
| `re3_ob` | `inc_re3ob_currencyservice_f1_1` | `f1` | `currencyservice` | `currencyservice` | PASS | PASS | 1.000 | 6 | 1 | 1800 -> 35 | 39.47s | 59855 | $0.01095 |
| `re3_ob` | `inc_re3ob_currencyservice_f1_2` | `f1` | `currencyservice` | `unknown` | MISS | FAIL | 0.000 | 6 | 1 | 1800 -> 29 | 54.42s | 58978 | $0.01121 |
| `re3_ob` | `inc_re3ob_currencyservice_f1_3` | `f1` | `currencyservice` | `currencyservice` | PASS | PASS | 1.000 | 6 | 1 | 1800 -> 28 | 43.74s | 62746 | $0.01146 |
| `re3_ob` | `inc_re3ob_emailservice_f1_1` | `f1` | `emailservice` | `emailservice` | PASS | PASS | 1.000 | 6 | 1 | 1800 -> 37 | 46.43s | 72348 | $0.01316 |
| `re3_ob` | `inc_re3ob_emailservice_f1_2` | `f1` | `emailservice` | `emailservice` | PASS | PASS | 1.000 | 6 | 1 | 1800 -> 35 | 58.10s | 75389 | $0.01352 |
| `re3_ob` | `inc_re3ob_emailservice_f1_3` | `f1` | `emailservice` | `emailservice` | PASS | PASS | 1.000 | 6 | 0 | 1800 -> 36 | 31.91s | 51312 | $0.00906 |
| `re3_ob` | `inc_re3ob_emailservice_f2_1` | `f2` | `emailservice` | `emailservice` | PASS | PASS | 1.000 | 6 | 1 | 1800 -> 37 | 39.35s | 69917 | $0.01255 |
| `re3_ob` | `inc_re3ob_emailservice_f2_2` | `f2` | `emailservice` | `emailservice` | PASS | PASS | 1.000 | 6 | 1 | 1800 -> 37 | 48.88s | 59060 | $0.01088 |
| `re3_ob` | `inc_re3ob_emailservice_f2_3` | `f2` | `emailservice` | `emailservice` | PASS | PASS | 1.000 | 6 | 1 | 1800 -> 37 | 39.74s | 59853 | $0.01085 |
| `re3_ob` | `inc_re3ob_emailservice_f3_1` | `f3` | `emailservice` | `emailservice` | PASS | PASS | 1.000 | 6 | 0 | 1800 -> 32 | 27.43s | 48376 | $0.00851 |
| `re3_ob` | `inc_re3ob_emailservice_f3_2` | `f3` | `emailservice` | `emailservice` | PASS | PASS | 1.000 | 6 | 1 | 1800 -> 36 | 36.10s | 61001 | $0.01098 |
| `re3_ob` | `inc_re3ob_emailservice_f3_3` | `f3` | `emailservice` | `emailservice` | PASS | PASS | 1.000 | 6 | 1 | 1800 -> 35 | 42.77s | 66269 | $0.01197 |
| `re3_ob` | `inc_re3ob_emailservice_f4_1` | `f4` | `emailservice` | `emailservice` | PASS | PASS | 1.000 | 6 | 1 | 1800 -> 32 | 44.33s | 51052 | $0.00958 |
| `re3_ob` | `inc_re3ob_emailservice_f4_2` | `f4` | `emailservice` | `emailservice` | PASS | PASS | 1.000 | 6 | 1 | 1800 -> 31 | 33.90s | 56992 | $0.01037 |
| `re3_ob` | `inc_re3ob_emailservice_f4_3` | `f4` | `emailservice` | `emailservice` | PASS | PASS | 1.000 | 6 | 1 | 1800 -> 34 | 43.20s | 58176 | $0.01062 |
| `re3_ob` | `inc_re3ob_emailservice_f5_1` | `f5` | `emailservice` | `emailservice` | PASS | PASS | 1.000 | 6 | 1 | 1800 -> 37 | 40.93s | 65267 | $0.01194 |
| `re3_ob` | `inc_re3ob_emailservice_f5_2` | `f5` | `emailservice` | `emailservice` | PASS | PASS | 1.000 | 6 | 1 | 1800 -> 37 | 41.90s | 61834 | $0.01127 |
| `re3_ob` | `inc_re3ob_emailservice_f5_3` | `f5` | `emailservice` | `emailservice` | PASS | PASS | 1.000 | 6 | 1 | 1800 -> 37 | 42.71s | 67166 | $0.01202 |

## 4. Failure & Verification Error Analysis

- **`inc_re3ob_adservice_f5_1`** (`f5`): expected `adservice`, predicted `unknown`, verified=`False`, hallucinated_ids=`[]`.
- **`inc_re3ob_adservice_f5_2`** (`f5`): expected `adservice`, predicted `unknown`, verified=`False`, hallucinated_ids=`[]`.
- **`inc_re3ob_currencyservice_f1_2`** (`f1`): expected `currencyservice`, predicted `unknown`, verified=`False`, hallucinated_ids=`[]`.
