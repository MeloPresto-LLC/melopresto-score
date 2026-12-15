// SPDX-License-Identifier: GPL-3.0-only

#import <AppKit/AppKit.h>
#import <Sparkle/Sparkle.h>

#include "directdownloadupdater.h"

@interface MeloPrestoSparkleUserDriver : SPUStandardUserDriver
@end

@implementation MeloPrestoSparkleUserDriver
- (void)showUpdatePermissionRequest:(SPUUpdatePermissionRequest*)request
    reply:(void (^)(SUUpdatePermissionResponse*))reply
{
    NSAlert* alert = [[NSAlert alloc] init];
    alert.messageText = @"Allow MeloPresto™ Score to check for updates on your computer?";
    alert.informativeText = @"You can change this choice later in MeloPresto™ Score settings.";
    [alert addButtonWithTitle:@"Allow"];
    [alert addButtonWithTitle:@"Don’t Allow"];
    const BOOL allow = [alert runModal] == NSAlertFirstButtonReturn;
    reply([[SUUpdatePermissionResponse alloc] initWithAutomaticUpdateChecks:allow
           sendSystemProfile:NO]);
}

@end

namespace {
SPUUpdater* updater = nil;
MeloPrestoSparkleUserDriver* userDriver = nil;
}

namespace muse::update {
void initDirectDownloadUpdater()
{
    if (updater == nil) {
        userDriver = [[MeloPrestoSparkleUserDriver alloc]
                      initWithHostBundle:[NSBundle mainBundle] delegate:nil];
        updater = [[SPUUpdater alloc]
                   initWithHostBundle:[NSBundle mainBundle]
                   applicationBundle:[NSBundle mainBundle]
                   userDriver:userDriver
                   delegate:nil];
        NSError* error = nil;
        [updater startUpdater:&error];
    }
}

void checkForDirectDownloadUpdates()
{
    initDirectDownloadUpdater();
    [updater checkForUpdates];
}
}
