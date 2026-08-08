# Refinements to Single-Region SSI Analytical Model

This document details the analytical model refinements implemented in [`SingleRegionAuroraDBLatencyAndAbortEstimator`](file:///home/bori/Documents/Thesis/GeoDist_DB_Evaluator/src/performance/latency_and_abort/SingleRegionAuroraDBLatencyAndAbortEstimator.cpp). The updates refine the contention window calculations in [`SingleRegionAuroraDBLatencyAndAbortEstimator::CalculateAbortProbability`](file:///home/bori/Documents/Thesis/GeoDist_DB_Evaluator/src/performance/latency_and_abort/SingleRegionAuroraDBLatencyAndAbortEstimator.cpp#L80-L136) used to estimate transaction abort probabilities under Serializable Snapshot Isolation (SSI) in a single-region database (e.g., Amazon Aurora DB).

---

## 1. Background & Concurrency Control Physics

Under PostgreSQL/Aurora-style Serializable Snapshot Isolation (SSI), transactions track read-write anti-dependencies ($rw$-antidependencies). A transaction $T_b$ is aborted at commit time if it acts as a pivot in a dangerous structure:
$$T_a \xrightarrow{rw} T_b \xrightarrow{rw} T_c$$
where $T_c$ has already committed before $T_b$ reaches its commit evaluation phase.

The probability of $T_b$ aborting is modeled as the joint probability of having an incoming $rw$-antidependency ($P_{\text{in}}$) and an outgoing $rw$-antidependency to a transaction that commits before $T_b$ ($P_{\text{out\_and\_commit}}$):
$$P_{\text{abort}}(T_b) = P_{\text{in}} \times P_{\text{out\_and\_commit}}$$

To accurately evaluate these probabilities using Poisson arrival processes, the analytical estimator requires precise exposure window durations ($W_{\text{in}}$ and $W_{\text{out\_and\_commit}}$) during which concurrent transactions can form these dependencies.

---

## 2. Refined Exposure Window Formulas

### 2.1 Incoming $RW$ Anti-Dependency Window ($W_{\text{in}}$)

* **Physical Semantics**: An incoming $rw$-antidependency $T_a \xrightarrow{rw} T_b$ occurs when $T_b$ writes to a key read by $T_a$ while $T_a$'s SIREAD lock is active.
  * **SIREAD Lock Lifetime of $T_a$**: $T_a$ acquires SIREAD locks during its read phase (modeled on average at $\frac{1}{2} T_{\text{read}, A}$) and holds them until it finishes committing at $D_a$. The active lock-holding duration is:
    $$\text{lock\_hold\_duration}_A = \max\left(0, D_a - \frac{1}{2} T_{\text{read}, A}\right)$$
  * **Write Lock Timing of $T_b$**: $T_b$ acquires write locks only at its pre-commit offset inside the database engine:
    $$\text{write\_acquire\_offset}_B = \text{pre\_commit}_B$$

* **Refined Formula**:
  $$W_{\text{in}} = \left(D_a - \frac{1}{2} T_{\text{read}, A}\right) + \text{pre\_commit}_B$$

* **Rationale for Real-World Accuracy**:
  The previous formula conservatively assumed a full overlap window of $D_a + D_b$. However, $T_a$ does not hold read locks during the first half of its read phase ($\frac{1}{2} T_{\text{read}, A}$), and $T_b$ does not write until its pre-commit phase ($\text{pre\_commit}_B$). Accounting for the actual phase offsets aligns the analytical model with physical lock acquisition and retention timelines.

---

### 2.2 Outgoing $RW$ Anti-Dependency & Commit Window ($W_{\text{out\_and\_commit}}$)

* **Physical Semantics**: An outgoing $rw$-antidependency $T_b \xrightarrow{rw} T_c$ occurs when $T_c$ writes to a key read by $T_b$. For this dependency to contribute to an SSI abort, $T_c$ must commit before $T_b$ completes its commit conflict check.
  * **SIREAD Acquisition of $T_b$**: $T_b$ acquires SIREAD locks on average halfway through its read phase ($\frac{1}{2} T_{\text{read}, B}$). Any write by $T_c$ before this point occurs prior to $T_b$'s read and is observed in $T_b$'s snapshot, creating no anti-dependency.
  * **Commit Check of $T_b$**: $T_b$ performs its SSI conflict validation at its pre-commit offset ($\text{pre\_commit}_B$).
  * **Commit Window for $T_c$**: For $T_c$ to form an outgoing $rw$-antidependency $T_b \xrightarrow{rw} T_c$ AND commit prior to $T_b$'s validation, $T_c$'s commit timestamp must land inside $T_b$'s active vulnerability window: between $\frac{1}{2} T_{\text{read}, B}$ and $\text{pre\_commit}_B$.

* **Refined Formula**:
  $$W_{\text{out\_and\_commit}} = \max\left(0, \text{pre\_commit}_B - \frac{1}{2} T_{\text{read}, B}\right)$$

* **Rationale for Real-World Accuracy**:
  The previous formula ($D_c + \text{pre\_commit}_B - \text{pre\_commit}_C$) attempted to bound start times using $T_c$'s internal execution parameters. In reality, the SSI abort condition depends strictly on $T_c$'s **commit event timestamp** falling within $T_b$'s vulnerability interval. Because commit arrival rates equal transaction throughput in steady state, the arrival exposure length is defined entirely by $T_b$'s SIREAD lock acquisition time and pre-commit check time.

---

## 3. Summary of Impact

By replacing coarse transaction-duration bounds with phase-aware lock acquisition and commit evaluation intervals:
1. **Phase-Aware Lock Lifecycles**: The model correctly reflects that locks are acquired and released at distinct phases within transaction execution rather than instantaneously at startup.
2. **Precise SSI Vulnerability Window**: The outgoing commit condition directly mirrors the database engine's validation check window, establishing a physically faithful analytical formulation for single-region SSI databases.
