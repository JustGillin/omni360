/*
FILE : SqliteRead.cpp
PROJECT : Omni360
DESCRIPTION : Rows out of an SQLite file, read-only. See SqliteRead.h.
*/

#include "SqliteRead.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SQL_MAX_COLUMNS 64
#define SQL_MAX_DEPTH   20 // B-tree depth; a real one is a handful

static unsigned long Be16(const unsigned char *p)
{
    return ((unsigned long)p[0] << 8) | p[1];
}

static unsigned long Be32(const unsigned char *p)
{
    return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16) | ((unsigned long)p[2] << 8) | p[3];
}

// SQLite's varint: up to nine bytes, seven bits each, big-endian; the ninth
// carries eight. Returns its length, 0 if it runs past end.
static int Varint(const unsigned char *p, const unsigned char *end, unsigned long long *out)
{
    unsigned long long v = 0;
    for (int i = 0; i < 9; ++i)
    {
        if (p + i >= end)
            return 0;
        if (i == 8)
        {
            v = (v << 8) | p[i];
            *out = v;
            return 9;
        }
        v = (v << 7) | (p[i] & 0x7F);
        if ((p[i] & 0x80) == 0)
        {
            *out = v;
            return i + 1;
        }
    }
    return 0;
}

bool SqlOpen(SqlDb *db, const char *path, unsigned long maxBytes)
{
    memset(db, 0, sizeof(*db));
    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return false;
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 512 || (unsigned long)size > maxBytes)
    {
        fclose(f);
        return false;
    }
    db->data = (unsigned char *)malloc((size_t)size);
    if (db->data == NULL || fread(db->data, 1, (size_t)size, f) != (size_t)size)
    {
        fclose(f);
        SqlClose(db);
        return false;
    }
    fclose(f);
    db->size = (unsigned long)size;
    if (memcmp(db->data, "SQLite format 3", 16) != 0)
    {
        SqlClose(db);
        return false;
    }
    db->pageSize = Be16(db->data + 16);
    if (db->pageSize == 1)
        db->pageSize = 65536;
    db->usable = db->pageSize - db->data[20];
    if (db->pageSize < 512 || db->usable < 480)
    {
        SqlClose(db);
        return false;
    }
    return true;
}

void SqlClose(SqlDb *db)
{
    free(db->data);
    memset(db, 0, sizeof(*db));
}

static const unsigned char *Page(const SqlDb *db, unsigned long n)
{
    if (n == 0 || (unsigned long long)n * db->pageSize > db->size)
        return NULL;
    return db->data + (n - 1) * db->pageSize;
}

void SqlText(const SqlValue &v, char *out, size_t outSize)
{
    if (outSize == 0)
        return;
    out[0] = '\0';
    if (v.type != SQL_TEXT || v.bytes == NULL)
        return;
    size_t n = (size_t)v.len < outSize - 1 ? (size_t)v.len : outSize - 1;
    memcpy(out, v.bytes, n);
    out[n] = '\0';
}

// One record: header of serial types, then the values. False if damaged.
static bool ParseRecord(const unsigned char *p, unsigned long len, SqlValue *values, int *count)
{
    const unsigned char *end = p + len;
    unsigned long long headerLen;
    int n = Varint(p, end, &headerLen);
    if (n == 0 || headerLen > len)
        return false;
    const unsigned char *types = p + n, *typesEnd = p + headerLen;
    const unsigned char *body = typesEnd;
    int c = 0;
    while (types < typesEnd && c < SQL_MAX_COLUMNS)
    {
        unsigned long long t;
        n = Varint(types, typesEnd, &t);
        if (n == 0)
            return false;
        types += n;
        SqlValue &v = values[c++];
        memset(&v, 0, sizeof(v));
        unsigned long size = 0;
        if (t == 0)
            v.type = SQL_NULL;
        else if (t >= 1 && t <= 6)
        {
            static const unsigned long kIntSize[7] = { 0, 1, 2, 3, 4, 6, 8 };
            size = kIntSize[t];
            if (body + size > end)
                return false;
            long long x = (body[0] & 0x80) ? -1 : 0;
            for (unsigned long k = 0; k < size; ++k)
                x = (x << 8) | body[k];
            v.type = SQL_INT;
            v.i = x;
        }
        else if (t == 7)
        {
            size = 8;
            if (body + size > end)
                return false;
            unsigned long long bits = 0;
            for (int k = 0; k < 8; ++k)
                bits = (bits << 8) | body[k];
            memcpy(&v.f, &bits, 8);
            v.type = SQL_FLOAT;
            v.i = (long long)v.f;
        }
        else if (t == 8 || t == 9)
        {
            v.type = SQL_INT;
            v.i = (long long)(t - 8);
        }
        else if (t >= 12)
        {
            size = (unsigned long)((t - (t & 1 ? 13 : 12)) / 2);
            if (body + size > end)
                return false;
            v.type = (t & 1) ? SQL_TEXT : SQL_BLOB;
            v.bytes = (const char *)body;
            v.len = (int)size;
        }
        else
            return false; // 10, 11: reserved
        body += size;
    }
    *count = c;
    return true;
}

// A leaf cell's whole payload: local, then any overflow pages. *owned says
// whether it was copied (and must be freed).
static const unsigned char *Payload(const SqlDb *db, const unsigned char *cell, const unsigned char *pageEnd,
                                    unsigned long long payloadLen, unsigned char **owned)
{
    *owned = NULL;
    const unsigned long U = db->usable;
    const unsigned long X = U - 35;
    if (payloadLen <= X)
        return cell + payloadLen <= pageEnd ? cell : NULL;

    const unsigned long M = ((U - 12) * 32 / 255) - 23;
    unsigned long K = M + (unsigned long)((payloadLen - M) % (U - 4));
    const unsigned long local = K <= X ? K : M;
    if (cell + local + 4 > pageEnd || payloadLen > 16 * 1024 * 1024)
        return NULL;
    unsigned char *buf = (unsigned char *)malloc((size_t)payloadLen);
    if (buf == NULL)
        return NULL;
    memcpy(buf, cell, local);
    unsigned long have = local;
    unsigned long next = Be32(cell + local);
    for (int guard = 0; have < payloadLen && next != 0 && guard < 100000; ++guard)
    {
        const unsigned char *page = Page(db, next);
        if (page == NULL)
            break;
        unsigned long take = U - 4;
        if (take > payloadLen - have)
            take = (unsigned long)(payloadLen - have);
        memcpy(buf + have, page + 4, take);
        have += take;
        next = Be32(page);
    }
    if (have < payloadLen)
    {
        free(buf);
        return NULL;
    }
    *owned = buf;
    return buf;
}

// Walks a table B-tree from root, calling fn for each row. False when fn
// said stop or the tree is damaged; *stopped tells which.
static bool WalkTable(const SqlDb *db, unsigned long root, SqlRowFn fn, void *ctx, int depth, bool *stopped)
{
    if (depth > SQL_MAX_DEPTH)
        return false;
    const unsigned char *page = Page(db, root);
    if (page == NULL)
        return false;
    const unsigned char *pageEnd = page + db->usable;
    const unsigned char *h = page + (root == 1 ? 100 : 0); // page 1 starts with the file header
    const int type = h[0];
    const unsigned long cells = Be16(h + 3);
    if (type == 0x05) // interior: children left of each key, then the right-most
    {
        const unsigned char *ptrs = h + 12;
        for (unsigned long i = 0; i < cells; ++i)
        {
            const unsigned char *cell = page + Be16(ptrs + i * 2);
            if (cell + 4 > pageEnd || !WalkTable(db, Be32(cell), fn, ctx, depth + 1, stopped))
                return false;
        }
        return WalkTable(db, Be32(h + 8), fn, ctx, depth + 1, stopped);
    }
    if (type != 0x0D) // a table leaf is all that's left
        return false;
    const unsigned char *ptrs = h + 8;
    for (unsigned long i = 0; i < cells; ++i)
    {
        const unsigned char *cell = page + Be16(ptrs + i * 2);
        if (cell >= pageEnd)
            return false;
        unsigned long long payloadLen, rowid;
        int n = Varint(cell, pageEnd, &payloadLen);
        if (n == 0)
            return false;
        cell += n;
        n = Varint(cell, pageEnd, &rowid);
        if (n == 0)
            return false;
        cell += n;
        unsigned char *owned;
        const unsigned char *payload = Payload(db, cell, pageEnd, payloadLen, &owned);
        if (payload == NULL)
            return false;
        SqlValue values[SQL_MAX_COLUMNS];
        int count = 0;
        const bool ok = ParseRecord(payload, (unsigned long)payloadLen, values, &count);
        bool more = true;
        if (ok)
            more = fn(ctx, values, count, (long long)rowid);
        free(owned);
        if (!ok)
            return false;
        if (!more)
        {
            *stopped = true;
            return false;
        }
    }
    return true;
}

struct RootFind
{
    const char *table;
    unsigned long root;
};

static bool FindRoot(void *ctx, const SqlValue *v, int count, long long)
{
    RootFind *find = (RootFind *)ctx;
    // sqlite_master: type, name, tbl_name, rootpage, sql
    if (count < 4 || v[0].type != SQL_TEXT || v[1].type != SQL_TEXT || v[3].type != SQL_INT)
        return true;
    if (v[0].len == 5 && memcmp(v[0].bytes, "table", 5) == 0 && v[1].len == (int)strlen(find->table) &&
        _strnicmp(v[1].bytes, find->table, v[1].len) == 0)
    {
        find->root = (unsigned long)v[3].i;
        return false;
    }
    return true;
}

bool SqlForEachRow(const SqlDb *db, const char *table, SqlRowFn fn, void *ctx)
{
    if (db == NULL || db->data == NULL)
        return false;
    RootFind find = { table, 0 };
    bool stopped = false;
    WalkTable(db, 1, FindRoot, &find, 0, &stopped);
    if (find.root == 0)
        return false;
    stopped = false;
    return WalkTable(db, find.root, fn, ctx, 0, &stopped) || stopped;
}
