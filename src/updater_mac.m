/*
 * The macOS side of the self-update (updater.c): ask once at launch, download in the background, then quit so
 * the swap script can replace the app. Written without ARC and without blocks so it also builds for Mac OS X 10.3.
 */
#import <Cocoa/Cocoa.h>

#include "updater.h"

#ifdef __clang__
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif

static const char *g_app;

@interface UpdaterUI : NSObject
- (void)check:(id)unused;
@end

@implementation UpdaterUI

/* worker thread */
- (void)check:(id)unused
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
    upd_t u;
    if (upd_check(g_app, &u))
        [self performSelectorOnMainThread:@selector(offer:)
                               withObject:[NSData dataWithBytes:&u length:sizeof u]
                            waitUntilDone:NO];
    [pool release];
}

- (void)offer:(NSData *)d
{
    upd_t u;
    [d getBytes:&u length:sizeof u];
    NSString *msg = [NSString stringWithFormat:@"%s %s is out (you have v%s).\n\nUpdate now? It downloads in the "
                                               @"background and %s restarts when it is done.",
                                               u.app, u.tag, upd_version(), u.app];
    if (NSRunAlertPanel(@"Update available", @"%@", @"Update Now", @"Not Now", nil, msg) != NSAlertDefaultReturn)
        return;
    [NSThread detachNewThreadSelector:@selector(install:) toTarget:self withObject:d];
}

/* worker thread */
- (void)install:(NSData *)d
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
    upd_t u;
    char err[256] = "";
    [d getBytes:&u length:sizeof u];
    int rc = upd_install(&u, err, sizeof err);
    NSString *es = [NSString stringWithUTF8String:err];
    if (!es)
        es = @"Update failed.";
    [self performSelectorOnMainThread:@selector(installed:)
                           withObject:[NSArray arrayWithObjects:[NSNumber numberWithInt:rc], es, d, nil]
                        waitUntilDone:NO];
    [pool release];
}

- (void)installed:(NSArray *)r
{
    if ([[r objectAtIndex:0] intValue] == 0) {
        [NSApp terminate:nil]; /* if a recording is running it asks first; the swap waits for the quit */
        return;
    }
    upd_t u;
    char page[200];
    [[r objectAtIndex:2] getBytes:&u length:sizeof u];
    upd_page(&u, page, sizeof page);
    if (NSRunAlertPanel(@"Update failed", @"%@\n\nOpen the download page instead?", @"Open Page", @"Cancel", nil,
                        [r objectAtIndex:1]) == NSAlertDefaultReturn) {
        NSString *ps = [NSString stringWithUTF8String:page];
        NSURL *url = ps ? [NSURL URLWithString:ps] : nil;
        if (url)
            [[NSWorkspace sharedWorkspace] openURL:url];
    }
}

@end

void upd_mac_start(const char *app)
{
    g_app = app;
    [NSThread detachNewThreadSelector:@selector(check:) toTarget:[[UpdaterUI alloc] init] withObject:nil];
}
