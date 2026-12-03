LuraXDB / AuraNanoD - Sprint 12
================================

Sprint goal
-----------
Implement a persistent sorted index for equality lookups on indexed columns.

Implemented
-----------
1. CREATE INDEX index_name ON table_name (column_name)
   - Registers the indexed column in data/schema_ext.dat.
   - Builds sorted index entries in data/schema_indexes.dat.
   - Existing rows are included when the index is created.

2. SELECT ... WHERE indexed_column = value
   - Uses binary search over the sorted index entries.
   - Other operators and non-indexed columns continue to use a table scan.
   - Numeric values use the engine's existing numeric comparison rules.

3. Index maintenance
   - Rebuilds the index after INSERT.
   - Rebuilds after DROP TABLE.
   - Rebuilds after COMMIT and ROLLBACK.
   - Rebuilds on the first SQL command after application startup, using the
     authoritative schema and row files. This also repairs a stale/missing
     index file after an unclean shutdown.

Files changed / added
---------------------
- src/SQL6.c                  Sprint 12 index implementation
- BUILD_SPRINT12.bat          C17 build command
- SPRINT12_README.txt         This document
- SPRINT12_TESTS.sql          Manual SQL verification sequence

Persistent files
----------------
- data/schema_ext.dat         Indexed-column flags (existing sidecar)
- data/schema_indexes.dat    Sorted index entries (new Sprint 12 sidecar)

Do not delete schema_ext.dat or schema_indexes.dat while keeping the same
schema and row data. If schema_indexes.dat is missing, it is rebuilt from
schema_ext.dat and schema_rows.dat on the next SQL command.

Build (Windows / MinGW GCC)
---------------------------
Run BUILD_SPRINT12.bat from the project root.

Equivalent command:
gcc -std=c17 -Wall -Wextra -Wpedantic src\Main.c src\Command.c src\Database.c src\storage.c src\PageManager.c src\BufferPool.c src\RecordManager.c src\SQLParser.c src\TableManager.c src\TableRecordManager.c src\SQL6.c -o Main.exe

Then run:
Main.exe

Important limitations
---------------------
- This is a sorted file index with binary search, not a B-tree or hash index.
- Sprint 12 accelerates equality predicates (=) only.
- Range predicates (!=, <, >, <=, >=), LIKE, joins and GROUP BY are not
  accelerated by this index implementation.
- The current schema engine has a fixed maximum of 1,000 rows, 32 tables and
  16 columns per table.
- The CREATE INDEX name is accepted by the SQL syntax, but the sidecar
  identifies an index by table ID and column number; it does not maintain
  a separate catalog of index names or support DROP INDEX.
- The legacy table manager and the schema-based SQL engine remain separate.
- Keep a backup of the entire data directory before testing on important data.
