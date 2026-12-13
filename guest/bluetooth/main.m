// SPDX-License-Identifier: GPL-3.0-or-later
#import <UIKit/UIKit.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>

static int request(const char *command, char *reply, size_t capacity) {
    NSString *path = [[NSBundle mainBundle] pathForResource:@"key" ofType:nil];
    if (!path) return -1;
    FILE *file = fopen(path.fileSystemRepresentation, "rb");
    if (!file) return -2;
    char line[128];
    size_t n = fread(line, 1, 64, file);
    fclose(file);
    if (n != 64 || strlen(command) > 60) return -3;
    n += snprintf(line + n, sizeof(line) - n, " %s\n", command);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -4;
    struct sockaddr_in addr = {.sin_len = sizeof(addr), .sin_family = AF_INET,
                               .sin_port = htons(37851), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    struct timeval timeout = {12, 0};
    int one = 1, result = -5;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    if (!connect(fd, (struct sockaddr *)&addr, sizeof(addr)) && write(fd, line, n) == (ssize_t)n) {
        result = -6;
        size_t used = 0;
        while (used < capacity - 1) {
            ssize_t count = read(fd, reply + used, capacity - used - 1);
            if (count < 0) break;
            if (!count) {
                reply[used] = 0;
                result = (int)used;
                break;
            }
            used += count;
        }
    }
    close(fd);
    return result;
}

#ifdef BLE_PROBE
int main(void) {
    @autoreleasepool {
        char buf[65536];
        int n = request("scan", buf, sizeof(buf));
        int count = 0;
        for (int i = 0; i < n; i++) if (buf[i] == '\n') count++;
        printf("guest BLE bytes=%d rows=%d error=%d\n", n, count, n > 0 && buf[0] == '!');
        return n < 0;
    }
}
#else
@interface BleApp : UIResponder <UIApplicationDelegate>
@property(nonatomic, strong) UIWindow *window;
@end

@implementation BleApp {
    UILabel *status;
    UIScrollView *list;
    BOOL busy;
    BOOL monitoring;
    char addresses[128][18];
}
- (UIButton *)button:(NSString *)title frame:(CGRect)frame action:(SEL)action {
    UIButton *b = [UIButton buttonWithType:UIButtonTypeSystem];
    b.frame = frame;
    [b setTitle:title forState:UIControlStateNormal];
    [b addTarget:self action:action forControlEvents:UIControlEventTouchUpInside];
    return b;
}
- (void)refresh:(NSString *)command {
    if (busy) return;
    busy = YES;
    BOOL scanning = [command isEqualToString:@"scan"];
    if (scanning) status.text = @"正在扫描…";
    dispatch_async(dispatch_get_global_queue(0, 0), ^{
        char buf[65536];
        int n = request(command.UTF8String, buf, sizeof(buf));
        NSString *text = n < 0 ? nil : [NSString stringWithUTF8String:buf];
        dispatch_async(dispatch_get_main_queue(), ^{
            self->busy = NO;
            if (!text) {
                self->status.text = [NSString stringWithFormat:@"代理通信失败（%d）", n];
                self->monitoring = NO;
                return;
            }
            if (!scanning) {
                self->status.text = [text stringByTrimmingCharactersInSet:NSCharacterSet.newlineCharacterSet];
                self->monitoring = [self->status.text hasPrefix:@"连接中"] || [self->status.text hasPrefix:@"已连接"];
                return;
            }
            for (UIView *v in self->list.subviews) if ([v isKindOfClass:UIButton.class]) [v removeFromSuperview];
            int row = 0;
            for (NSString *line in [text componentsSeparatedByString:@"\n"]) {
                if (line.length < 19 || row >= 128 || [line characterAtIndex:17] != ' ') continue;
                memcpy(self->addresses[row], line.UTF8String, 17);
                self->addresses[row][17] = 0;
                NSString *label = [NSString stringWithFormat:@"%@   ·   %@", [line substringFromIndex:18],
                                   [line substringWithRange:NSMakeRange(12, 5)]];
                UIButton *b = [self button:label frame:CGRectMake(0, row * 52, self->list.bounds.size.width, 50)
                                     action:@selector(selectDevice:)];
                b.tag = row++;
                [self->list addSubview:b];
            }
            self->list.contentSize = CGSizeMake(self->list.bounds.size.width, row * 52);
            self->status.text = [text hasPrefix:@"!"] ? [text substringFromIndex:1] :
                [NSString stringWithFormat:@"发现 %d 台可连接的 BLE 设备", row];
        });
    });
}
- (void)scan { [self refresh:@"scan"]; }
- (void)closeLink { [self refresh:@"close"]; }
- (void)poll:(NSTimer *)timer { if (monitoring) [self refresh:@"status"]; }
- (void)selectDevice:(UIButton *)sender {
    if (busy) return;
    status.text = @"连接中…";
    [self refresh:[NSString stringWithFormat:@"connect %s", addresses[sender.tag]]];
}
- (BOOL)application:(UIApplication *)app didFinishLaunchingWithOptions:(NSDictionary *)options {
    CGRect bounds = UIScreen.mainScreen.bounds;
    CGFloat w = bounds.size.width;
    self.window = [[UIWindow alloc] initWithFrame:bounds];
    UIViewController *root = [UIViewController new];
    self.window.rootViewController = root;
    root.view.backgroundColor = UIColor.systemBackgroundColor;
    UILabel *title = [[UILabel alloc] initWithFrame:CGRectMake(24, 68, w-48, 45)];
    title.font = [UIFont boldSystemFontOfSize:30];
    title.text = @"蓝牙 · BLE";
    [root.view addSubview:title];
    status = [[UILabel alloc] initWithFrame:CGRectMake(24, 118, w-48, 38)];
    status.adjustsFontSizeToFitWidth = YES;
    [root.view addSubview:status];
    [root.view addSubview:[self button:@"重新扫描" frame:CGRectMake(10, 164, w/2-10, 46) action:@selector(scan)]];
    [root.view addSubview:[self button:@"断开连接" frame:CGRectMake(w/2, 164, w/2-10, 46) action:@selector(closeLink)]];
    list = [[UIScrollView alloc] initWithFrame:CGRectMake(16, 222, w-32, bounds.size.height-250)];
    [root.view addSubview:list];
    [self.window makeKeyAndVisible];
    [NSTimer scheduledTimerWithTimeInterval:2 target:self selector:@selector(poll:) userInfo:nil repeats:YES];
    [self scan];
    return YES;
}
@end
int main(int argc, char **argv) {
    @autoreleasepool { return UIApplicationMain(argc, argv, nil, @"BleApp"); }
}
#endif
