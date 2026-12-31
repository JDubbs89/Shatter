#import "Link.h"
#import <UIKit/UIKit.h>
#include <atomic>

@interface LinkView : UIViewController
@end

@implementation LinkView {
    UIStackView *_stack;
    UITextField *_send, *_code;
    NSString *_offer;
    UILabel *_sharing;
    UISwitch *_encrypt;
    UILabel *_status;
    std::atomic<bool> _listening;
    BOOL _stopping;
}

- (UITextField *)field:(NSString *)key placeholder:(NSString *)hint fallback:(NSString *)initial {
    UITextField *field = [UITextField new];
    field.borderStyle = UITextBorderStyleRoundedRect;
    field.placeholder = hint;
    field.accessibilityLabel = hint;
    field.autocorrectionType = UITextAutocorrectionTypeNo;
    field.autocapitalizationType = UITextAutocapitalizationTypeNone;
    field.text = [linkSettings() stringForKey:key] ?: initial;
    [_stack addArrangedSubview:field];
    return field;
}

- (void)button:(NSString *)text action:(SEL)action {
    UIButton *button = [UIButton buttonWithType:UIButtonTypeSystem];
    [button setTitle:text forState:UIControlStateNormal];
    [button addTarget:self action:action forControlEvents:UIControlEventTouchUpInside];
    [_stack addArrangedSubview:button];
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.systemBackgroundColor;
    _stack = [UIStackView new];
    _stack.axis = UILayoutConstraintAxisVertical;
    _stack.spacing = 10;
    _stack.translatesAutoresizingMaskIntoConstraints = NO;
    [self.view addSubview:_stack];
    UILayoutGuide *guide = self.view.safeAreaLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[
        [_stack.topAnchor constraintEqualToAnchor:guide.topAnchor constant:16],
        [_stack.leadingAnchor constraintEqualToAnchor:guide.leadingAnchor constant:20],
        [_stack.trailingAnchor constraintEqualToAnchor:guide.trailingAnchor constant:-20]]];
    UILabel *title = [UILabel new];
    title.text = @"Shatter Link";
    title.font = [UIFont preferredFontForTextStyle:UIFontTextStyleTitle1];
    [_stack addArrangedSubview:title];
    _send = [self field:@"send" placeholder:@"Send stream" fallback:@"Phone"];
    UILabel *privacy = [UILabel new];
    privacy.text = @"Encrypt outgoing audio";
    _encrypt = [UISwitch new];
    _encrypt.on = [linkSettings() boolForKey:@"encrypt"];
    UIStackView *row = [[UIStackView alloc] initWithArrangedSubviews:@[privacy,_encrypt]];
    [_stack addArrangedSubview:row];
    [self button:@"Save channel settings" action:@selector(save)];
    _sharing = [UILabel new];
    [_stack addArrangedSubview:_sharing];
    [NSTimer scheduledTimerWithTimeInterval:0.5 repeats:YES block:^(NSTimer *timer) {
        self->_sharing.text = [linkSettings() stringForKey:@"broadcastState"];
    }];
    [self button:@"Browse broadcasts" action:@selector(browse)];
    _code = [self field:@"pin" placeholder:@"Eight-digit sender code" fallback:@""];
    _code.secureTextEntry = YES;
    _code.keyboardType = UIKeyboardTypeNumberPad;
    [self button:@"Listen / stop listening" action:@selector(listen)];
    RPSystemBroadcastPickerView *picker = [[RPSystemBroadcastPickerView alloc] initWithFrame:CGRectMake(0,0,48,48)];
    picker.preferredExtension = [NSBundle.mainBundle.bundleIdentifier stringByAppendingString:@".share"];
    picker.showsMicrophoneButton = NO;
    [_stack addArrangedSubview:picker];
    [picker.heightAnchor constraintEqualToConstant:48].active = YES;
    _status = [UILabel new];
    _status.numberOfLines = 0;
    _status.text = @"Trusted LAN only. Save the name, then tap broadcast to share app audio. Video and microphone samples are ignored.";
    [_stack addArrangedSubview:_status];
}

- (BOOL)store {
    [self.view endEditing:YES];
    try {
        shatter::link::Codec check(_send.text.UTF8String);
        shatter::link::Socket probe;
        probe.send(shatter::link::address(INADDR_BROADCAST, shatter::link::discovery_port), "");
    } catch (const std::exception& e) {
        _status.text = [NSString stringWithUTF8String:e.what()];
        return NO;
    }
    NSUserDefaults *prefs = linkSettings();
    [prefs setBool:_encrypt.on forKey:@"encrypt"];
    [prefs setObject:_send.text forKey:@"send"];
    return YES;
}

- (void)save { if ([self store]) _status.text = @"Saved. Tap broadcast to share playback."; }

- (void)browse {
    _offer = nil;
    _status.text = @"Searching…";
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0), ^{
        try {
            NSString *found = [NSString stringWithUTF8String:shatter::link::scan().c_str()];
            dispatch_async(dispatch_get_main_queue(), ^{
                self->_status.text = found.length ? @"Select a sender" : @"No broadcasts found";
                if (!found.length) return;
                UIAlertController *menu = [UIAlertController alertControllerWithTitle:@"Broadcasts"
                    message:nil preferredStyle:UIAlertControllerStyleAlert];
                for (NSString *item in [found componentsSeparatedByString:@"\n"]) {
                    if (!item.length) continue;
                    NSString *name = [item componentsSeparatedByString:@"@"].firstObject;
                    NSString *label = [NSString stringWithFormat:@"%@ · %@ · %@", [item containsString:@"@E"] ? @"Encrypted" : @"Plain", name, [item substringFromIndex:item.length-6]];
                    [menu addAction:[UIAlertAction actionWithTitle:label style:UIAlertActionStyleDefault
                        handler:^(UIAlertAction *action) { self->_offer = item; self->_status.text = label; }]];
                }
                [menu addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:nil]];
                [self presentViewController:menu animated:YES completion:nil];
            });
        } catch (const std::exception& e) {
            NSString *message = [NSString stringWithUTF8String:e.what()];
            dispatch_async(dispatch_get_main_queue(), ^{ self->_status.text = message; });
        }
    });
}

- (void)listen {
    if (_stopping) return;
    if (_listening.load()) { _stopping = YES; _listening = false; return; }
    if (![self store]) return;
    if (!_offer || _code.text.length != 8) { _status.text = @"Select a broadcast and enter the code."; return; }
    NSString *pin = _code.text, *offer = _offer;
    _code.text = @"";
    _listening = true;
    _status.text = @"Pairing";
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0), ^{
        NSString *result = @"Stopped";
        try {
            shatter::link::Endpoint source(offer.UTF8String, pin.UTF8String);
            while (self->_listening.load() && source.alive() && !source.paired())
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (!source.alive()) throw std::runtime_error(source.state());
            if (!self->_listening.load()) throw std::runtime_error("Stopped");
            dispatch_async(dispatch_get_main_queue(), ^{ self->_status.text = @"Paired"; });
            AVAudioSession *session = AVAudioSession.sharedInstance;
            NSError *error = nil;
            [session setCategory:AVAudioSessionCategoryPlayback error:&error];
            [session setActive:YES error:&error];
            AVAudioEngine *engine = [AVAudioEngine new];
            AVAudioPlayerNode *player = [AVAudioPlayerNode new];
            AVAudioFormat *format = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:48000 channels:2];
            [engine attachNode:player];
            [engine connect:player to:engine.mainMixerNode format:format];
            if (![engine startAndReturnError:&error]) throw std::runtime_error("Cannot start audio engine");
            [player play];
            auto slots = dispatch_semaphore_create(4);
            int16_t samples[512];
            while (self->_listening.load() && source.alive()) {
                @autoreleasepool {
                    if (dispatch_semaphore_wait(slots, dispatch_time(DISPATCH_TIME_NOW, 100 * NSEC_PER_MSEC))) continue;
                    int n = source.read(samples);
                    if (!n) { dispatch_semaphore_signal(slots); break; }
                    AVAudioPCMBuffer *buffer = [[AVAudioPCMBuffer alloc] initWithPCMFormat:format frameCapacity:n];
                    buffer.frameLength = n;
                    for (int i = 0; i < n; ++i)
                        for (int c = 0; c < 2; ++c) buffer.floatChannelData[c][i] = samples[2*i+c]/32768.f;
                    [player scheduleBuffer:buffer completionHandler:^{ dispatch_semaphore_signal(slots); }];
                }
            }
            [player stop];
            [engine stop];
            [session setActive:NO error:nullptr];
        } catch (const std::exception& e) { result = [NSString stringWithUTF8String:e.what()]; }
        dispatch_async(dispatch_get_main_queue(), ^{
            self->_stopping = NO;
            self->_listening = false;
            self->_status.text = result;
        });
    });
}
@end

@interface LinkApp : UIResponder <UIApplicationDelegate>
@property(nonatomic, strong) UIWindow *window;
@end
@implementation LinkApp
- (BOOL)application:(UIApplication *)app didFinishLaunchingWithOptions:(NSDictionary *)options {
    self.window = [[UIWindow alloc] initWithFrame:UIScreen.mainScreen.bounds];
    self.window.rootViewController = [LinkView new];
    [self.window makeKeyAndVisible];
    return YES;
}
@end
int main(int argc, char **argv) {
    @autoreleasepool { return UIApplicationMain(argc, argv, nil, NSStringFromClass(LinkApp.class)); }
}
