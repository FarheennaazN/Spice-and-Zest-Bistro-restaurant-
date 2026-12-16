#ifndef DATABASE_H
#define DATABASE_H

#include "third_party/sqlite3.h"

/* Global database handle initialized at startup */
extern sqlite3 *g_db;

/* Initialize SQLite database, enable FKs/WAL, create schema, and seed initial data */
int db_init(const char *db_path);

/* Close database cleanly */
void db_close(void);

/* Execute a non-query SQL statement (internal/DDL use only) */
int db_exec(const char *sql);

/* Begin / Commit / Rollback transactions */
int db_begin_tx(void);
int db_commit_tx(void);
int db_rollback_tx(void);

#endif /* DATABASE_H */
