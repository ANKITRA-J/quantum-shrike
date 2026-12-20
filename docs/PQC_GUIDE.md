# Post-Quantum Cryptography (PQC) Guide — SQC-1 on Shrike-Fi

This guide explains **why post-quantum cryptography matters**, how **`ML-KEM` (FIPS 203)**, **`SLH-DSA` (FIPS 205)**, and **Hybrid `X25519 + ML-KEM-768`** actually work, and how SQC-1 executes them on real **Vicharak Shrike-Fi** silicon (`SLG47910` FPGA + `ESP32-S3FN8` hardware SHA-256 DMA).

> **Setup & Flashing:** [README.md](../README.md)  
> **System Architecture, Memory Map & All Labs:** [PROJECT_GUIDE.md](PROJECT_GUIDE.md)  
> [Current wire format](PROTOCOL.md) · [Known-answer cases and live tests](TESTING.md)
>
> This is a learning lab. Studio returns demo keys and intermediate values for inspection. Keep the server local and use disposable inputs.

## Contents
1. [Why PQC Exists — "Harvest Now, Decrypt Later" & Mosca's Theorem](#1-why-pqc-exists--harvest-now-decrypt-later--moscas-theorem)
2. [NIST 2024–2026 PQC Standards Map](#2-nist-20242026-pqc-standards-map)
3. [Key & Signature Size Graphs (Classical vs PQC)](#3-key--signature-size-graphs-classical-vs-pqc)
4. [ML-KEM (FIPS 203) — Lattice Math, FO Check & 7-Stage NTT](#4-ml-kem-fips-203--lattice-math-fo-check--7-stage-ntt)
5. [LWE Noise Margin & FPGA vs ESP32-S3 Benchmarks](#5-lwe-noise-margin--fpga-vs-esp32-s3-benchmarks)
6. [SLH-DSA-SHA2-128f (FIPS 205) — Stateless Hash-Based Signatures](#6-slh-dsa-sha2-128f-fips-205--stateless-hash-based-signatures)
7. [Hybrid key exchange demonstration](#7-hybrid-key-exchange-demonstration)
8. [Where the PQC Code Lives in SQC-1](#8-where-the-pqc-code-lives-in-sqc-1)

---

## 1. Why PQC Exists — "Harvest Now, Decrypt Later" & Mosca's Theorem

Encrypted data stolen **today** can be saved and unlocked **years later** once a cryptographically relevant quantum computer (CRQC) can run **Shor's algorithm**. **Mosca's Theorem** captures the deadline in one inequality:

> **Migration is urgent whenever `X + Y > Z`**  
> `X` = how many years your data must stay secret  
> `Y` = how many years it takes to upgrade your systems  
> `Z` = estimated years until a large quantum computer arrives

```mermaid
flowchart LR
    NOW["Today\n(Traffic Encrypted\nwith RSA / X25519)"] -->|"Attacker records\nciphertext now"| STORE["Archive\n(Held for X years)"]
    NOW -->|"Engineering migration\n(Y years)"| UPGRADED["PQC / Hybrid\nDeployed"]
    STORE -->|"CRQC arrives\n(Z years from now)"| SHOR["Shor's Algorithm\nUnlocks RSA / ECC"]
    UPGRADED -.->|"Safe if\nX + Y <= Z"| SAFE["Secrets Stay\nProtected"]
    SHOR -.->|"Exposed if\nX + Y > Z"| LEAK["Harvest Now,\nDecrypt Later!"]
```

### How Quantum Algorithms Hit Today's Cryptography

| Classical Algorithm | Quantum Attack | Real-World Impact | Practical Fix |
| :--- | :--- | :--- | :--- |
| **RSA-2048 / 4096** | **Shor's** (exponential speedup) | **Completely broken** | `ML-KEM` (KEM) / `ML-DSA` (signatures) |
| **ECDH / ECDSA / X25519** | **Shor's** (discrete log) | **Completely broken** | `X25519MLKEM768` hybrid |
| **AES-128** | **Grover's** (quadratic speedup) | Effective security drops toward ~64 bits | Upgrade to **`AES-256`** |
| **SHA-256** | **Grover's** (preimage) | Still strong (~128-bit quantum preimage bound) | **`SHA-384` / `SHA-512`** preferred |

---

## 2. NIST 2024–2026 PQC Standards Map

| Standard | Role | Hard Math Family | Example use | Status in SQC-1 |
| :--- | :--- | :--- | :--- | :--- |
| **`FIPS 203` · `ML-KEM`** | Key Exchange (KEM) | Module-LWE lattice | Key establishment | **Live on `SLG47910` FPGA (`0x50`) + `ESP32-S3`** |
| **`FIPS 204` · `ML-DSA`** | Digital Signatures | Module-LWE lattice | TLS certificates, firmware signing | Reference topic in UI |
| **`FIPS 205` · `SLH-DSA`** | Stateless Signatures | `SHA-256` hash trees | Root CAs, high-assurance fallback | **Live on `ESP32-S3` HW SHA-256 DMA** |
| **`HQC`** *(NIST 2025 backup)* | Backup KEM | Error-correcting codes | Hedge if lattice math weakens | Reference topic in UI |
| **`FN-DSA` (`Falcon`)** | Compact Signatures | NTRU lattice | Bandwidth-constrained certs (draft) | Reference topic in UI |

---

## 3. Key & Signature Size Graphs (Classical vs PQC)

One major trade-off of post-quantum crypto is **larger keys, ciphertexts, and signatures** compared to `X25519` (`32 B`):

```mermaid
xychart-beta
    title "Client Public Key Material (Bytes)"
    x-axis ["X25519 pk", "ML-KEM-512 pk", "ML-KEM-768 pk", "Hybrid key material", "ML-KEM-1024 pk"]
    y-axis "Size (Bytes)" 0 --> 1700
    bar [32, 800, 1184, 1216, 1568]
```

And for **stateless hash-based signatures** (`SLH-DSA-SHA2-128f`), keys are tiny (`32 B` / `64 B`) while the signature itself is **`17,088 B`**:

| Algorithm | Public Key | Secret Key | Ciphertext / Signature | Notes |
| :--- | :---: | :---: | :---: | :--- |
| **`X25519`** | `32 B` | `32 B` | `32 B` (shared secret) | Fast, tiny — **broken by Shor's** |
| **`ML-KEM-512`** (`k=2`) | `800 B` | `1,632 B` | `768 B` (`ct`) | NIST Category 1 |
| **`ML-KEM-768`** (`k=3`) | `1,184 B` | `2,400 B` | `1,088 B` (`ct`) | NIST Category 3 |
| **`ML-KEM-1024`** (`k=4`) | `1,568 B` | `3,168 B` | `1,568 B` (`ct`) | NIST Category 5 |
| **`Hybrid X25519 + ML-KEM-768`** | **`1,216 B`** | `2,432 B` | `1,120 B` | Both classic + PQC combined |
| **`SLH-DSA-SHA2-128f`** | `32 B` | `64 B` | **`17,088 B`** (`sig`) | Stateless hash-based signature |

---

## 4. `ML-KEM` (FIPS 203) — Lattice Math, FO Check & 7-Stage NTT

### 4.1 Intuitive Idea: Module-LWE ("Equations with Tiny Noise")
Suppose Alice sends Bob a public polynomial matrix **A** and vector **t = A·s + e (mod 3329)**, where **s** is secret and **e** is a tiny random error (`±2` or `±3`).
- Anyone who knows **s** cancels **A·s** cleanly and rounds away the tiny error **e** to recover the message.
- An eavesdropper (even with a quantum computer) sees only noisy linear equations over a high-dimensional lattice — no fast quantum shortcut like Shor's is known.

In SQC-1, every polynomial has **`n = 256`** coefficients modulo **`q = 3329`**, using **`k = 2, 3, 4`** polynomials per vector (`ML-KEM-512 / 768 / 1024`).

### 4.2 Why the `SLG47910` FPGA Runs the 7-Stage NTT
Multiplying two `256`-coefficient polynomials directly takes $256^2 = 65,536$ multiply-adds. The **Number Theoretic Transform (NTT)** maps polynomials into frequency-like slots modulo `3329` in **7 butterfly layers** so multiplication drops to $O(n \log n)$:

```mermaid
flowchart LR
    POLY["Polynomial a(x)\n256 coeffs mod 3329"] --> S1["Stage 1\nlen = 128"]
    S1 --> S2["Stage 2\nlen = 64"]
    S2 --> S3["Stage 3\nlen = 32"]
    S3 --> S4["Stage 4\nlen = 16"]
    S4 --> S5["Stage 5\nlen = 8"]
    S5 --> S6["Stage 6\nlen = 4"]
    S6 --> S7["Stage 7\nlen = 2"]
    S7 --> NTT["NTT Domain\n128 degree-1 pairs\n(fast multiply on MCU)"]
    NTT --> INTT["Inverse NTT (7 stages)\nback to time domain"]
```

- The **7-Stage NTT** tab shows the input and seven layers calculated on the host. Only the endpoints come back from the board. The live test checks the forward transform and the inverse round trip.
- Because combining `BASEMUL_ACC` and `NTT/INTT` hit `646 / 560 SLG_LUT`, `sqc_mlkem.bin` focuses strictly on `NTT / INTT` (`443 / 560 SLG_LUT`, `79%`, `12.24 MHz` PLL, `1.5 MHz` SPI).

### 4.3 KeyGen → Encaps → Decaps & Fujisaki–Okamoto (FO) Implicit Rejection

Why does `ML-KEM` wrap raw lattice encryption (`K-PKE`) with the **Fujisaki–Okamoto (FO) transform**?  
Without FO, an attacker can flip 1 bit of ciphertext and learn information about Alice's secret key from whether decryption fails. With FO ON, Alice **re-encrypts** the candidate message and compares ciphertexts in constant time; on any mismatch she silently outputs a deterministic pseudorandom rejection key instead of leaking the error!

```mermaid
sequenceDiagram
    autonumber
    participant Alice as Alice (Decaps / Board)
    participant Chan as Channel (Clean or 1-bit Flipped)
    participant Bob as Bob (Encaps)

    Alice->>Bob: Send public key ek = (A seed, t = A·s + e)
    Bob->>Bob: Pick random m -> derive (K, r) via SHA3-512
    Bob->>Chan: ct = K-PKE.Encrypt(ek, m, r)
    Chan->>Alice: Deliver ct (or ct' with 1 bit flipped!)
    Alice->>Alice: m' = K-PKE.Decrypt(dk, ct')
    Alice->>Alice: Re-derive (K', r') & re-encrypt ct_check = Encrypt(ek, m', r')
    alt ct_check == ct' (Clean Channel)
        Alice-->>Alice: Accept shared secret K' (matches Bob's K)
    else ct_check != ct' (Tampered Ciphertext)
        Alice-->>Alice: Return the implicit rejection value
    end
```

---

## 5. LWE Noise Margin & FPGA vs ESP32-S3 Benchmarks

The plots below show earlier measurements taken before the SPI changes. For a fresh comparison, Studio gives the board the same 96 bytes of test input on both paths. It checks agreement on the resulting shared secret as well as each path’s own round trip.

### 5.1 Measured LWE Noise Margin (vs Decode Limit `q/4 = 832`)
Decoding flips a bit only if accumulated noise exceeds **`q / 4 ≈ 832`**. All three `ML-KEM` parameter sets executed on the connected Shrike-Fi stay comfortably below that threshold:

```mermaid
xychart-beta
    title "Measured Peak LWE Noise vs Decode Ceiling q/4 = 832 (Lower = Safer Margin)"
    x-axis ["ML-KEM-512 (k=2)", "ML-KEM-768 (k=3)", "ML-KEM-1024 (k=4)", "Decode Limit (q/4)"]
    y-axis "Noise Magnitude (mod 3329)" 0 --> 900
    bar [624, 639, 688, 832]
```

*(Note: values `624 / 639 / 688` are the board's live `last_dec_margin` values reported during the `ML-KEM-512/768/1024` hardware test — all decoded cleanly with `ss_match = True` and `fo_rej = True`.)*

### 5.2 Earlier `ML-KEM` Latency — FPGA NTT Offload vs `ESP32-S3` Software

```mermaid
xychart-beta
    title "End-to-End ML-KEM Latency on Shrike-Fi (ms, Lower Is Faster)"
    x-axis ["ML-KEM-512 (k=2)", "ML-KEM-768 (k=3)", "ML-KEM-1024 (k=4)"]
    y-axis "Total Time (ms)" 0 --> 620
    bar [290.1, 422.6, 573.0]
    bar [77.4, 125.5, 190.9]
```
*(Series 1 = `SLG47910` FPGA NTT offload over `1.5 MHz` 1-bit SPI · Series 2 = `240 MHz` `ESP32-S3` software)*

> **Key Engineering Takeaway:** In this earlier run, full `ML-KEM` runs **~3×–3.7× faster in ESP32-S3 software** than offloading NTT over `1.5 MHz` 1-bit SPI because SPI polynomial transfers dominate total runtime. The FPGA bitstream still performs bit-exact `NTT/INTT` (`0` mismatches) and proves how real interconnect bottlenecks decide whether an accelerator actually wins.

---

## 6. `SLH-DSA-SHA2-128f` (FIPS 205) — Stateless Hash-Based Signatures

The lab implements the SHA2-128f parameter set of [FIPS 205](https://doi.org/10.6028/NIST.FIPS.205). Pure signing and verification use the external message format `0x00 || len(ctx) || ctx || message`. The length is one byte. Studio uses an empty context and accepts 1–200 UTF-8 bytes. The reference tests also cover nonempty contexts. The [test guide](TESTING.md) lists the public cases used to compare complete keys and signatures.

```mermaid
flowchart TB
    PK["Public Key (32 B)\n(PK.seed + Root Hash)"] --> HT["Hypertree of XMSS Merkle Trees\n(Authenticates layers without keeping state)"]
    HT --> WOTS["WOTS+ One-Time Signatures\n(Hash chains authenticate lower tree roots)"]
    WOTS --> FORS["FORS Few-Time Signature\n(Signs the actual message digest)"]
    FORS --> MSG["Message (arbitrary length)\ne.g. 'SQC-1 Shrike-Fi HW-SHA256'"]
    SIG["Total Signature Size: 17,088 B\n(sent alongside pk = 32 B)"] --- FORS
    SIG --- WOTS
    SIG --- HT
```

### Earlier `SLH-DSA-SHA2-128f` timing on `ESP32-S3` Hardware SHA-256 DMA (`esp_sha`)

```mermaid
xychart-beta
    title "Earlier SLH-DSA-SHA2-128f Runtime on ESP32-S3 HW SHA-256 (ms)"
    x-axis ["KeyGen", "Verify (6,113 hashes)", "Sign (105,199 hashes)"]
    y-axis "Time (ms)" 0 --> 3700
    bar [146, 199, 3422]
```

- **Verified live results:** `verify_ok = True`, `tamper_rejected = True`, `pk = 32 B`, `sk = 64 B`, `sig = 17,088 B`.
- **Why signing is ~17× slower than verifying:** Signing computes **`105,199` SHA-256 calls** across the Merkle/WOTS+/FORS trees (`3,422 ms`), while verification recomputes only **`6,113` hashes** (`199 ms`). On-chip DMA SHA-256 (`esp_sha(SHA2_256, ...)`) keeps both practical on a microcontroller!

---

## 7. Hybrid key exchange demonstration

Studio calculates an X25519 exchange on the host and an ML-KEM exchange on the Shrike-Fi. For ML-KEM-768, the client contributes a 32-byte X25519 public key and a 1,184-byte ML-KEM encapsulation key. The server contributes a 32-byte public key and a 1,088-byte ciphertext. The chart counts these components only.

```mermaid
sequenceDiagram
    participant UI as Studio
    participant Host as Python
    participant Board as Shrike-Fi
    UI->>Host: Start demo
    Host->>Host: Generate X25519 key pairs and compare both secrets
    Host->>Board: Run ML-KEM with the selected parameter set
    Board-->>Host: Return both demo secrets and timings
    Host->>Host: Combine each pair of secrets with the X25519 public keys
    Host-->>UI: Report agreements and display the selected scenario
```

The demo compares `SHA3-256(ssX || ssK || AlicePub || BobPub)` on each side. The two public keys in this expression are the X25519 keys. Scenario switches change the hypothetical outcome shown in the UI. They leave the cryptographic calculations unchanged.

The host check includes a vector from [RFC 7748 section 6.1](https://www.rfc-editor.org/rfc/rfc7748#section-6.1). This demonstration omits the transcript, authentication, key schedule and record protection of [TLS 1.3](https://www.rfc-editor.org/rfc/rfc8446). It opens no TLS connection. The 1,216-byte number excludes ClientHello framing and extensions.

---

## 8. Where the PQC Code Lives in SQC-1

| Component | Repository File |
| :--- | :--- |
| **`Keccak-f[1600]` (`SHA3-256/512`, `SHAKE128/256`) + Full FIPS 203 `ML-KEM-{512,768,1024}` + FO** | [sqc_pqc_full.hpp](../ref/sqc_pqc_full.hpp) |
| **FIPS 205 `SLH-DSA-SHA2-128f` (HW DMA `esp_sha` on ESP32-S3, portable on host)** | [sqc_slhdsa.hpp](../ref/sqc_slhdsa.hpp) |
| **Bit-exact `q=3329` NTT/INTT C++ golden model** | [sqc_ref_mlkem.hpp](../ref/sqc_ref_mlkem.hpp) |
| **`SLG47910` ML-KEM NTT/INTT Verilog RTL** | [sqc_mlkem_top.v](../fpga/rtl/mlkem/sqc_mlkem_top.v), [modmul_3329.v](../fpga/rtl/mlkem/modmul_3329.v) |
| **ESP32-S3 FPGA hot-swap & PQC command handlers** | [main.cpp](../firmware/src/main.cpp) |
| **Pure-Python RFC 7748 `X25519` + Hybrid API + Studio Bridge** | [studio_server.py](../host/studio_server.py) |
| **Interactive PQC Lab UI & 14-step Guide Mode** | [index.html](../host/studio/index.html) |
