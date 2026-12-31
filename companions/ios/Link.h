#import <AVFoundation/AVFoundation.h>
#import <ReplayKit/ReplayKit.h>
#include "../network.hpp"
#include <memory>

static NSUserDefaults *linkSettings() {
    NSString *suite = [NSBundle.mainBundle objectForInfoDictionaryKey:@"ShatterGroup"];
    return [[NSUserDefaults alloc] initWithSuiteName:suite];
}
