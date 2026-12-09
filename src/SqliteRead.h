#ifndef SQLITE_READ_H
#define SQLITE_READ_H

// ---------------------------------------------------------------------------
// Reading a table out of an SQLite file, without SQLite
// ---------------------------------------------------------------------------
//
// Aurora keeps its library in SQLite (Data\Databases\content.db and
// settings.db); this reads their rows for the importer (AuroraImport.h).
// Read-only, whole file in memory, every row of one table in rowid order -
// no queries, no indexes, no journal (a file mid-write may read stale,
// which for an import is fine). The format is SQLite's documented file
// format: https://www.sqlite.org/fileformat.html - a table is a B-tree of
// pages, each row a record of typed values, long ones carried on in
// overflow pages.

#include <stddef.h> // size_t

enum SqlType
{
    SQL_NULL,
    SQL_INT,
    SQL_FLOAT,
    SQL_TEXT,
    SQL_BLOB
};

struct SqlValue
{
    int type;          // SqlType
    long long i;       // SQL_INT (and SQL_FLOAT truncated)
    double f;          // SQL_FLOAT
    const char *bytes; // SQL_TEXT / SQL_BLOB: not NUL-terminated; valid during the callback only
    int len;
};

struct SqlDb
{
    unsigned char *data;
    unsigned long size;
    unsigned long pageSize;
    unsigned long usable; // page size less the reserved bytes at each page's end
};

// Reads the file. False if it isn't there or isn't SQLite (or is over
// maxBytes, so a stray file can't take the memory).
bool SqlOpen(SqlDb *db, const char *path, unsigned long maxBytes);
void SqlClose(SqlDb *db);

// Each row of table: its values in column order (a column added to the
// table after the row was written reads as NULL past count), and its rowid -
// which is an INTEGER PRIMARY KEY column's value; that column itself reads
// NULL. Return false from the callback to stop. False if there's no such
// table or the file is damaged.
typedef bool (*SqlRowFn)(void *ctx, const SqlValue *values, int count, long long rowid);
bool SqlForEachRow(const SqlDb *db, const char *table, SqlRowFn fn, void *ctx);

// A text value copied out, NUL-terminated and cut to fit; "" for anything else.
void SqlText(const SqlValue &v, char *out, size_t outSize);

#endif
