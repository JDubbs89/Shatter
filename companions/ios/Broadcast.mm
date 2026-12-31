#import "Link.h"

@interface ShatterBroadcast : RPBroadcastSampleHandler
@end

@implementation ShatterBroadcast {
    std::unique_ptr<shatter::link::Endpoint> _sender;
    BOOL _paired;
    AVAudioConverter *_converter;
    AVAudioFormat *_wire;
}

- (void)fail:(NSString *)message {
    [linkSettings() removeObjectForKey:@"broadcastState"];
    _sender.reset();
    [self finishBroadcastWithError:[NSError errorWithDomain:@"Shatter" code:1
        userInfo:@{NSLocalizedDescriptionKey: message}]];
}

- (void)broadcastStartedWithSetupInfo:(NSDictionary *)setupInfo {
    _paired = NO;
    NSUserDefaults *prefs = linkSettings();
    NSString *name = [prefs stringForKey:@"send"];
    if (!name.length) { [self fail:@"Save the name in Shatter Link first."]; return; }
    try {
        _sender = std::make_unique<shatter::link::Endpoint>(name.UTF8String, "", false, nullptr, 0, [prefs boolForKey:@"encrypt"]);
        [prefs setObject:[NSString stringWithUTF8String:_sender->state().c_str()] forKey:@"broadcastState"];
    } catch (const std::exception& e) {
        [self fail:[NSString stringWithUTF8String:e.what()]];
        return;
    }
    _wire = [[AVAudioFormat alloc] initWithCommonFormat:AVAudioPCMFormatInt16
        sampleRate:48000 channels:2 interleaved:YES];
}

- (void)processSampleBuffer:(CMSampleBufferRef)sample withType:(RPSampleBufferType)type {
    if (_sender && !_sender->alive()) { [self fail:[NSString stringWithUTF8String:_sender->state().c_str()]]; return; }
    if (_sender && !_paired && _sender->paired()) {
        _paired = YES;
        [linkSettings() setObject:@"Paired" forKey:@"broadcastState"];
    }
    if (!_paired || type != RPSampleBufferTypeAudioApp || !_sender || !CMSampleBufferDataIsReady(sample)) return;
    const auto frames = CMSampleBufferGetNumSamples(sample);
    if (frames <= 0 || frames > 65536) return;
    AVAudioFormat *format = [[AVAudioFormat alloc] initWithCMAudioFormatDescription:
        CMSampleBufferGetFormatDescription(sample)];
    if (!format || format.sampleRate < 8000) return;
    if (![_converter.inputFormat isEqual:format]) {
        _converter = [[AVAudioConverter alloc] initFromFormat:format toFormat:_wire];
        if (!_converter) { [self fail:@"Unsupported playback format"]; return; }
    }
    AVAudioPCMBuffer *input = [[AVAudioPCMBuffer alloc] initWithPCMFormat:format frameCapacity:frames];
    input.frameLength = (AVAudioFrameCount)frames;
    if (CMSampleBufferCopyPCMDataIntoAudioBufferList(sample, 0, (int32_t)frames, input.mutableAudioBufferList)) return;
    AVAudioPCMBuffer *output = [[AVAudioPCMBuffer alloc] initWithPCMFormat:_wire
        frameCapacity:(AVAudioFrameCount)(frames * 48000 / format.sampleRate + 64)];
    __block BOOL used = NO;
    NSError *error = nil;
    [_converter convertToBuffer:output error:&error withInputFromBlock:
        ^AVAudioBuffer *(AVAudioPacketCount packets, AVAudioConverterInputStatus *status) {
            if (used) { *status = AVAudioConverterInputStatus_NoDataNow; return nil; }
            used = YES;
            *status = AVAudioConverterInputStatus_HaveData;
            return input;
        }];
    if (error || !_sender->write(output.audioBufferList->mBuffers[0].mData, output.frameLength))
        [self fail:error.localizedDescription ?: @"Unable to send to console."];
}

- (void)broadcastFinished { [linkSettings() removeObjectForKey:@"broadcastState"]; _sender.reset(); }
@end
