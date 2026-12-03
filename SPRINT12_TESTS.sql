-- LuraXDB Sprint 12 manual verification
-- Run each statement in the LuraXDB CLI. Use a fresh test database or
-- choose a table name that does not already exist.

CREATE TABLE s12_people (ID INT, NAME VARCHAR(40));
INSERT INTO s12_people VALUES (3, 'three');
INSERT INTO s12_people VALUES (1, 'one');
INSERT INTO s12_people VALUES (2, 'two');

-- Build an index over existing rows.
CREATE INDEX idx_s12_people_id ON s12_people (ID);

-- Expected: exactly the row with ID 2.
SELECT * FROM s12_people WHERE ID = 2;

-- Expected: newly inserted row is also found through the index.
INSERT INTO s12_people VALUES (4, 'four');
SELECT * FROM s12_people WHERE ID = 4;

-- Transaction rollback must remove the inserted row and refresh the index.
BEGIN
INSERT INTO s12_people VALUES (9, 'nine');
ROLLBACK
SELECT * FROM s12_people WHERE ID = 9;

-- Restart LuraXDB, then verify the persisted index is rebuilt and usable.
SELECT * FROM s12_people WHERE ID = 1;
