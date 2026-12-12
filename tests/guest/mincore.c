// SPDX-License-Identifier: GPL-3.0-or-later

#include <errno.h>
#include <sqlite3.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

int main(void) {
  int bad = 0;
  size_t page = (size_t)getpagesize();
  char* m = mmap(NULL, 3 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
  m[0] = 1;
  munmap(m + 2 * page, page);
  char vec[3] = {9, 9, 9};
  int r = mincore(m, 3 * page, vec);
  printf("mapped range: %d; touched %d, hole %d\n", r, vec[0] & MINCORE_INCORE, vec[2] & MINCORE_INCORE);
  bad += r != 0 || !(vec[0] & MINCORE_INCORE) || (vec[2] & MINCORE_INCORE);

  char one = 9;
  r = mincore((void*)main, 8, &one);
  printf("code: %d, in core %d\n", r, one & MINCORE_INCORE);
  bad += r != 0 || !(one & MINCORE_INCORE);

  errno = 0;
  r = mincore((void*)0xffffff8000000000ull, 8, &one);
  printf("outside the user range: %d errno %d\n", r, errno);
  bad += r != 0;

  sqlite3* db = NULL;
  sqlite3_open(":memory:", &db);
  sqlite3_stmt* st = NULL;
  const void* module = NULL;
  if (sqlite3_prepare_v2(db, "SELECT fts3_tokenizer(?)", -1, &st, NULL) == SQLITE_OK) {
    sqlite3_bind_text(st, 1, "simple", -1, SQLITE_STATIC);
    if (sqlite3_step(st) == SQLITE_ROW && sqlite3_column_bytes(st, 0) == sizeof module)
      memcpy(&module, sqlite3_column_blob(st, 0), sizeof module);
  }
  sqlite3_finalize(st);
  int reg = -1;
  if (module && sqlite3_prepare_v2(db, "SELECT fts3_tokenizer(?, ?)", -1, &st, NULL) == SQLITE_OK) {
    sqlite3_bind_text(st, 1, "mine", -1, SQLITE_STATIC);
    sqlite3_bind_blob(st, 2, &module, sizeof module, SQLITE_STATIC);
    reg = sqlite3_step(st);
    sqlite3_finalize(st);
  }
  int made = sqlite3_exec(db, "CREATE VIRTUAL TABLE t USING fts3(body, tokenize=mine)", NULL, NULL, NULL);
  printf("fts3_tokenizer: module %s, registered %s, table %s\n", module ? "found" : "missing",
         reg == SQLITE_ROW ? "yes" : "no", made == SQLITE_OK ? "created" : "failed");
  bad += !module || reg != SQLITE_ROW || made != SQLITE_OK;
  sqlite3_close(db);

  printf(bad ? "FAILED\n" : "done\n");
  return 0;
}
