// SPDX-License-Identifier: GPL-3.0-or-later
extern int open(const char *, int, ...), close(int), printf(const char *, ...);
extern long read(int, void *, unsigned long), write(int, const void *, unsigned long);

int main(void) {
    int fd = open("/dev/idroid-ble", 2);
    if (fd < 0) {
        printf("ble-probe: unavailable\n");
        return 1;
    }
    if (write(fd, "scan\n", 5) != 5) {
        close(fd);
        return 2;
    }
    char buf[4096];
    long n;
    int rows = 0, error = 0;
    while ((n = read(fd, buf, sizeof buf)) > 0) {
        if (!rows && buf[0] == '!') error = 1;
        for (long i = 0; i < n; ++i) rows += buf[i] == '\n';
    }
    close(fd);
    printf("ble-probe: rows=%d error=%d\n", rows, error || n < 0);
    return error || n < 0;
}
