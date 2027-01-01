// SPDX-License-Identifier: GPL-3.0-or-later
typedef struct { BOOL enabled; double x, y; } FormsPoint;

char *icli_remote_json(void) {
    return icli_json_or_empty(@{@"total": @(5L), @"remote": @"x"});
}
