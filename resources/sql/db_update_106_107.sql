#if ENGINE == MARIADB
USE ##;
-- !
#endif

ALTER TABLE Messages ADD COLUMN json_data TEXT;
-- !
ALTER TABLE Messages ADD COLUMN contents_kind INTEGER NOT NULL DEFAULT 0;
