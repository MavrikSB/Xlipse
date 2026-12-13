// SPDX-License-Identifier: GPL-3.0-or-later
#import <CoreBluetooth/CoreBluetooth.h>
#import <UIKit/UIKit.h>

@interface NativeApp : UIResponder <UIApplicationDelegate, CBCentralManagerDelegate, CBPeripheralDelegate> {
  UILabel *status;
  CBCentralManager *manager;
  CBPeripheral *peer;
}
@property(strong) UIWindow *window;
@end
@implementation NativeApp
- (BOOL)application:(UIApplication *)app didFinishLaunchingWithOptions:(NSDictionary *)options {
  self.window = [[UIWindow alloc] initWithFrame:UIScreen.mainScreen.bounds];
  UIViewController *root = [UIViewController new];
  self.window.rootViewController = root;
  root.view.backgroundColor = UIColor.systemBackgroundColor;
  status = [[UILabel alloc] initWithFrame:CGRectMake(16, 130, 350, 50)];
  status.text = @"Starting CoreBluetooth";
  [root.view addSubview:status];
  [self.window makeKeyAndVisible];
  manager = [[CBCentralManager alloc] initWithDelegate:self queue:nil];
  return YES;
}
- (void)centralManagerDidUpdateState:(CBCentralManager *)m {
  status.text = [NSString stringWithFormat:@"CoreBluetooth state %ld", m.state];
  if (m.state == 5) {
    status.text = @"Scanning for Windows GATT";
    [m scanForPeripheralsWithServices:
            [NSArray arrayWithObject:[CBUUID UUIDWithString:@"55a1ba27-8d11-4049-9ec8-3c90631b563e"]]
                              options:nil];
  }
}
- (void)centralManager:(CBCentralManager *)m
    didDiscoverPeripheral:(CBPeripheral *)p
        advertisementData:(NSDictionary *)a
                     RSSI:(NSNumber *)r {
  if (peer) return;
  peer = p;
  [m stopScan];
  status.text = @"Windows found, connecting";
  [m connectPeripheral:p options:nil];
}
- (void)centralManager:(CBCentralManager *)m didFailToConnectPeripheral:(CBPeripheral *)p error:(NSError *)e {
  status.text = @"Windows found, connection failed";
}
- (void)centralManager:(CBCentralManager *)m didConnectPeripheral:(CBPeripheral *)p {
  status.text = @"Connected, discovering services";
  p.delegate = self;
  [p discoverServices:[NSArray
                          arrayWithObject:[CBUUID UUIDWithString:@"55a1ba27-8d11-4049-9ec8-3c90631b563e"]]];
}
- (void)peripheral:(CBPeripheral *)p didDiscoverServices:(id)e {
  status.text = [NSString stringWithFormat:@"Windows GATT services %lu", p.services.count];
  if (p.services.count)
    [p discoverCharacteristics:
            [NSArray arrayWithObject:[CBUUID UUIDWithString:@"55a1ba28-8d11-4049-9ec8-3c90631b563e"]]
                    forService:[p.services objectAtIndex:0]];
}
- (void)peripheral:(CBPeripheral *)p didDiscoverCharacteristicsForService:(CBService *)s error:(NSError *)e {
  status.text = [NSString stringWithFormat:@"Characteristics %lu", s.characteristics.count];
  if (s.characteristics.count) [p readValueForCharacteristic:[s.characteristics objectAtIndex:0]];
}
- (void)peripheral:(CBPeripheral *)p
    didUpdateValueForCharacteristic:(CBCharacteristic *)c
                              error:(NSError *)e {
  status.text = e ? @"Read failed" : [[NSString alloc] initWithData:c.value encoding:NSUTF8StringEncoding];
}
@end
int main(int argc, char **argv) {
  @autoreleasepool {
    return UIApplicationMain(argc, argv, nil, @"NativeApp");
  }
}
