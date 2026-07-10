# TPC-C Workload Breakdown: New-Order & Payment Transactions

The TPC-C benchmark simulates a wholesale supplier infrastructure. **New-Order** and **Payment** are the core read-write transactions of the suite, representing roughly 88% of the overall workload mix.

---

## 1. New-Order Transaction (~45% of Workload Mix)

The New-Order transaction is a mid-complexity read-write transaction that simulates a customer placing a new order. It features a variable loop size N, which represents the number of items ordered. N is selected uniformly from **5 to 15 items** (averaging **10 items per transaction**).

### Warehouse Routing Rules (Local vs. Remote)
* **Transaction Home:** The transaction is always anchored at a designated "home" warehouse (`W_ID`), which is determined by the terminal initiating the request.
* **The 1% Rule:** For each of the N items in the order loop, a supplying warehouse ID (`OL_SUPPLY_W_ID`) is chosen.
  * **99% of the time**, the item is supplied by the local home warehouse.
  * **1% of the time**, the item is deliberately chosen from a *remote* warehouse (selected uniformly from all other warehouses in the system).
  * If a transaction has multiple items, it is highly possible to mix local and remote warehouse reads/updates within a single execution block. If a system has only 1 warehouse configured ($W=1$), all accesses are strictly local.

### Key Access Breakdown per Table

| Table Name | Read Keys | Update Keys (Existing) | Insert Keys (New Rows) | Core Operation Details & Path Isolation |
| :--- | :--- | :--- | :--- | :--- |
| **Warehouse** | 1 | 0 | 0 | **Always Local.** Reads 1 row from the home warehouse (`W_ID`) to fetch the local tax rate (`W_TAX`). |
| **District** | 1 | 1 | 0 | **Always Local.** Performed as a `SELECT ... FOR UPDATE` on 1 row within the home warehouse. It reads the local district tax (`D_TAX`) and updates the next available order ID (`D_NEXT_O_ID = D_NEXT_O_ID + 1`). This is a notorious serialization bottleneck. |
| **Customer** | 1 | 0 | 0 | **Always Local.** Reads 1 row belonging to the home warehouse/district to retrieve the customer's discount rate (`C_DISCOUNT`), credit status, and last name. |
| **Orders** | 0 | 0 | 1 | **Always Local.** Inserts 1 new row into the home warehouse/district to log order metadata. |
| **New-Order** | 0 | 0 | 1 | **Always Local.** Inserts 1 row into the home warehouse/district to mark this specific order as pending fulfillment. |
| **Item** | N *(avg. 10)* | 0 | 0 | **Global / Non-Partitioned.** The Item table is global and independent of the warehouse scaling factor. Point-reads N distinct rows to fetch item prices (`I_PRICE`) and names. |
| **Stock** | N *(avg. 10)* | N *(avg. 10)* | 0 | **Potentially Remote (1% per item).** Read-modify-write on N rows. Fetches current inventory (`S_QUANTITY`), decrements it, and updates YTD statistics in place. If an item falls into the 1% cross-warehouse bucket, this forces a point-read and point-update on a Stock row located at a **remote warehouse partition**. |
| **Order-Line**| 0 | 0 | N *(avg. 10)* | **Always Local.** Inserts N rows to log the line-item specifics. Even if an item is sourced from a remote warehouse, the `Order-Line` records are written strictly to the local home warehouse partition where the parent `Orders` row resides. |

*Note on New-Order:* In 1% of transactions, an invalid item ID is deliberately chosen to test the system's ability to roll back the entire transaction after making modifications.

---

## 2. Payment Transaction (~43% of Workload Mix)

The Payment transaction is a lightweight read-write transaction that processes a customer payment, updates balances, and appends data to a tracking history log.

### Warehouse Routing Rules (Local vs. Remote)
* **Transaction Home:** The transaction is anchored at a designated "home" warehouse (`W_ID`), representing the merchant taking the payment.
* **The 15% Rule:** The customer making the payment can belong to a different warehouse.
  * **85% of the time**, the customer belongs to the local home warehouse (`C_W_ID = W_ID`).
  * **15% of the time**, the customer belongs to a *remote* warehouse (`C_W_ID \= W_ID`). This simulates a customer traveling or paying a cross-regional balance.

### Key Access Breakdown per Table

| Table Name | Read Keys | Update Keys (Existing) | Insert Keys (New Rows) | Core Operation Details & Path Isolation |
| :--- | :--- | :--- | :--- | :--- |
| **Warehouse** | 1 | 1 | 0 | **Always Local.** Read-modify-write on 1 row to increment the *home* warehouse's year-to-date revenue (`W_YTD += amount`) and pull local address details. |
| **District** | 1 | 1 | 0 | **Always Local.** Read-modify-write on 1 row to increment the *home* district's year-to-date revenue (`D_YTD += amount`). |
| **Customer** | *Variable* | 1 | 0 | **Potentially Remote (15% chance).** <br>• **Case A (40%):** Looked up directly by primary key (`C_ID`) $\rightarrow$ **Read 1 row**.<br>• **Case B (60%):** Looked up by last name (`C_LAST`). This triggers a secondary index range-scan, retrieving an average of 3 matching customer records to pick the median row.<br>The selected customer record always undergoes an in-place update to modify their balance (`C_BALANCE -= amount`), increment year-to-date payments, and adjust payment counts. If the customer has bad credit, an additional string is appended to the `C_DATA` field. In 15% of payments, this step jumps to a **remote warehouse partition**. |
| **History** | 0 | 0 | 1 | **Always Local.** Inserts 1 row containing the transaction details. This record is written strictly to the local home warehouse/district partition where the terminal is connected, regardless of where the customer record resides. |

---

## Architectural Implications Summary

* **New-Order** creates a fine-grained, intra-transaction mix of local updates and append-only inserts. It splits its write load almost evenly between updating existing structural tables (District, Stock) and pushing new entries into growing tables (Orders, New-Order, Order-Line). If 1% remote routing triggers, it introduces distributed locking and multi-partition coordination for the single transaction execution block.
* **Payment** presents a clear split: 85% of transactions are fully isolated to a single local warehouse partition, while 15% become cross-partition operations. From a storage view, it performs hot-spot, highly contested in-place updates on structural data (Warehouse, District) combined with a high-throughput, strictly append-only entry into the History table.