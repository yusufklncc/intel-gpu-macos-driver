// SPDX-License-Identifier: MIT
// vplay FILE SECS: play a video looped in a 1280x720 window with AVPlayer (the system's decoder path), then quit.
// The player of the display boost's video cost (docs/design/DESIGN-display-boost.md, 14 and 16 Nov): AVPlayer, so the
// system's decoder and WindowServer's compositing of a video layer; muted; the window floats over the desktop.
// clang -fobjc-arc -framework Cocoa -framework AVFoundation -o vplay vplay.m
// night-dispboost.sh: VIDEO_CMD="$HOME/b580/vplay /path/to/clip.mp4 50"
#import <Cocoa/Cocoa.h>
#import <AVFoundation/AVFoundation.h>
int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc < 3) { fprintf(stderr, "usage: vplay FILE SECS\n"); return 2; }
        [NSApplication sharedApplication]; [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        NSURL *u = [NSURL fileURLWithPath:[NSString stringWithUTF8String:argv[1]]];
        AVPlayerItem *it = [AVPlayerItem playerItemWithURL:u];
        AVQueuePlayer *p = [AVQueuePlayer queuePlayerWithItems:@[]];
        AVPlayerLooper *lp = [AVPlayerLooper playerLooperWithPlayer:p templateItem:it]; (void)lp;
        p.muted = YES;
        NSScreen *scr = NSScreen.screens[0];
        NSRect r = NSMakeRect(NSMidX(scr.frame) - 640, NSMidY(scr.frame) - 360, 1280, 720);
        NSWindow *w = [[NSWindow alloc] initWithContentRect:r styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO];
        w.title = @"vplay"; w.level = NSStatusWindowLevel;
        NSView *v = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 1280, 720)]; v.wantsLayer = YES;
        AVPlayerLayer *pl = [AVPlayerLayer playerLayerWithPlayer:p]; pl.frame = v.bounds; [v.layer addSublayer:pl];
        w.contentView = v; [w orderFrontRegardless];
        [p play];
        double secs = atof(argv[2]);
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(secs * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
            printf("vplay: %s rate %.1f status %ld\n", argv[1], p.rate, (long)p.currentItem.status); fflush(stdout); [NSApp terminate:nil]; });
        [NSApp run];
    }
    return 0;
}
