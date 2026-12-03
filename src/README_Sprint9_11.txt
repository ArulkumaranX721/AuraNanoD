LuraXDB Sprint 9-11 extension patch
=================================

Files:
- SQL6.c: replacement for src/SQL6.c
- Command.c: replacement for src/Command.c

Apply:
1. Back up your project first.
2. Replace AuraNanoD/src/SQL6.c with SQL6.c from this patch.
3. Replace AuraNanoD/src/Command.c with Command.c from this patch.
4. Compile using your existing GCC command.

Supported SQL:
  ALTER TABLE employees ADD NOT NULL (email);
  ALTER TABLE employees ADD UNIQUE (email);
  ALTER TABLE employees ADD PRIMARY KEY (id);

  CREATE INDEX idx_employees_email ON employees (email);

  BEGIN;
  INSERT INTO employees VALUES (1, 'Arul', 'arul@example.com');
  ROLLBACK;
  -- or COMMIT;

  DROP TABLE employees;

Notes / limitations:
- Constraint syntax is ALTER TABLE ... ADD [CONSTRAINT name] PRIMARY KEY/UNIQUE/NOT NULL (column).
  Inline constraints in CREATE TABLE are not implemented in this patch.
- Index command currently persists an index flag/definition on the column and reports that
  Sprint 12 adds a persistent sorted index and binary-search acceleration for equality predicates (=).
- BEGIN/COMMIT/ROLLBACK snapshot and restore schema-based rows/schema in memory. Sidecar constraint/index changes are not transactionally rolled back.
- DROP TABLE removes the schema-based table and its rows/constraint flags. The legacy TableManager's table entry is retained; recreating the same name reuses its table ID.
- Constraints and index flags use ./data/schema_ext.dat. Keep this file with your data folder.
- Make a backup of ./data before testing DROP TABLE or transactions.

Sprint 12 follow-up:
- CREATE INDEX now builds data/schema_indexes.dat.
- SELECT equality predicates on indexed columns use binary search.
- See ../SPRINT12_README.txt and ../SPRINT12_TESTS.sql for details and limits.
