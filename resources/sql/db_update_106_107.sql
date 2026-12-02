#if ENGINE == SQLITE
BEGIN IMMEDIATE;
-- !
ALTER TABLE Messages ADD COLUMN json_data TEXT;
-- !
ALTER TABLE Messages ADD COLUMN contents_kind INTEGER NOT NULL DEFAULT 0;
-- !
UPDATE Information SET inf_value = '107' WHERE inf_key = 'schema_version';
-- !
COMMIT;
#elif ENGINE == MARIADB
USE ##;
-- !
/* DDL commits implicitly. Check which columns are missing so this step can be retried. */
SET @rssguard_107_columns = (
  SELECT CONCAT_WS(', ',
    IF(COUNT(CASE WHEN COLUMN_NAME = 'json_data' THEN 1 END) = 0, 'ADD COLUMN json_data TEXT', NULL),
    IF(COUNT(CASE WHEN COLUMN_NAME = 'contents_kind' THEN 1 END) = 0,
       'ADD COLUMN contents_kind INTEGER NOT NULL DEFAULT 0', NULL))
  FROM information_schema.COLUMNS
  WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'Messages'
);
-- !
SET @rssguard_107_sql = IF(@rssguard_107_columns = '', 'SELECT 1',
                         CONCAT('ALTER TABLE Messages ', @rssguard_107_columns));
-- !
PREPARE rssguard_107_stmt FROM @rssguard_107_sql;
-- !
EXECUTE rssguard_107_stmt;
-- !
DEALLOCATE PREPARE rssguard_107_stmt;
#endif
