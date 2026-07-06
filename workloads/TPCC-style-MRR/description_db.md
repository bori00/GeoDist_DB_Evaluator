# TPC-C Schema Scaling: Key/Row Counts by Warehouse Count ($W$)

In TPC-C, the scale factor is directly determined by the number of configured warehouses ($W$). Except for the static global catalog table (**Item**), all tables scale linearly with $W$.

---

## 1. Static Initial Data Size (At Database Load)

The following formula calculates the exact number of rows (primary keys) populated into each table during the initial benchmark data generation.

| Table Name | Primary Key Composition | Cardinality (Row Count) Formula | Rows for $W=1$ | Rows for $W=1,000$ |
| :--- | :--- | :--- | :--- | :--- |
| **Item** | `I_ID` | **100,000** *(Static)* | 100,000 | 100,000 |
| **Warehouse** | `W_ID` | $W$ | 1 | 1,000 |
| **District** | `W_ID, D_ID` | $W \times 10$ | 10 | 10,000 |
| **Customer** | `W_ID, D_ID, C_ID` | $W \times 30,000$ | 30,000 | 30,000,000 |
| **Stock** | `W_ID, I_ID` | $W \times 100,000$ | 100,000 | 100,000,000 |
| **Orders** | `W_ID, D_ID, O_ID` | $W \times 30,000$ | 30,000 | 30,000,000 |
| **New-Order** | `W_ID, D_ID, O_ID` | $W \times 9,000$ | 9,000 | 9,000,000 |
| **Order-Line**| `W_ID, D_ID, O_ID, OL_NUMBER` | $W \times \sim300,000$ *(avg. 10 per order)* | ~300,000 | ~300,000,000 |
| **History** | *None (Strict Append-Only)* | $W \times 30,000$ | 30,000 | 30,000,000 |

---

## 2. Dynamic Runtime Table Behaviors

As transactions are processed, some tables remain strictly fixed in size, while others grow infinitely or fluctuate dynamically.

### A. Static/Fixed Tables (Size Never Changes)
* **Item:** Pure static lookup catalog.
* **Warehouse & District:** Acts as an organization tree topology. Their row sizes never change post-initialization.
* **Stock:** Contains the inventory relationship matrix for every item at every warehouse. It maps a fixed 100,000 items to $W$ warehouses; row updates occur in-place, meaning the key size remains strictly constant at $W \times 100,000$.

### B. Monotonically Growing Tables (Grow Linearly Over Time)
* **Orders:** Every successful `New-Order` transaction appends exactly **1 row** to this table.
* **Order-Line:** Every successful `New-Order` transaction inserts between 5 and 15 items, appending a mean average of **10 rows** per transaction. This quickly renders `Order-Line` the single largest table in terms of disk footprint and key storage requirements.
* **History:** Every `Payment` transaction appends exactly **1 row**. Because it has no primary key, it is treated as a log-structured append file or an LSM-tree insertion point.

### C. Oscillating Tables (Fluctuate within Boundaries)
* **New-Order:** This table acts as a temporary task queue for pending fulfillments.
    * The `New-Order` transaction inserts **1 row** per order.
    * The asynchronous `Delivery` transaction reads the oldest pending order ID for a district, processes it, and **deletes** that row.
    * In a healthy database system executing under steady state, this table hovers near its initial size ($9,000 \times W$) or expands slowly depending on the built-in delivery processing delay.