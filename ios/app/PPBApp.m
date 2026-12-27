/*
 * PeepeeBox for iOS - the app: the Machine Manager (a list of the images in the
 * app's Documents folder) and the cabinet (the picture, touch, Credit, Setup).
 * UIKit, built in code: no storyboard.  The emulator is libPeepeeBox.dylib,
 * reached through ppb.h only.
 */
#import <UIKit/UIKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include "ppb.h"

static NSString *DocsDir(void)
{
    return NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES).firstObject;
}

/* roms/ and the seeded nvr/ ship in the bundle; the cabinet's own are in
   Documents.  ROMs are refreshed, the nvram is copied only where missing. */
static void SeedDocs(void)
{
    NSFileManager *fm  = NSFileManager.defaultManager;
    NSString      *res = NSBundle.mainBundle.resourcePath;
    for (NSString *name in @[ @"roms", @"nvr" ]) {
        NSString *src = [res stringByAppendingPathComponent:name];
        NSString *dst = [DocsDir() stringByAppendingPathComponent:name];
        if (![fm fileExistsAtPath:src])
            continue;
        if ([name isEqualToString:@"roms"])
            [fm removeItemAtPath:dst error:nil];
        if (![fm fileExistsAtPath:dst])
            [fm copyItemAtPath:src toPath:dst error:nil];
    }
}

/* ---- shared high scores ------------------------------------------------------ */

/* A group's page (https://.../g/<code>, scores-server/) is both the leaderboard
   and what the app talks to. Before a game starts the image's scores go there and
   everybody's come back; while it runs the two are exchanged every few seconds,
   and leaving it sends the last ones. Without a link nothing is ever sent. */
@interface Scores : NSObject
@end
@implementation Scores
/* What was set here (empty: sharing was turned off); before that, the link this copy of
   the app was built with, if any (ios/app/scores-link.txt). */
+ (NSString *)link
{
    NSString *s = [NSUserDefaults.standardUserDefaults stringForKey:@"scoresLink"];
    if (!s) {
        NSString *f = [NSBundle.mainBundle pathForResource:@"scores-link" ofType:@"txt"];
        s = f ? [NSString stringWithContentsOfFile:f encoding:NSUTF8StringEncoding error:nil] : nil;
    }
    return s ? [self clean:s] : nil;
}

/* The link as the app keeps it, or nil if that is not one. */
+ (NSString *)clean:(NSString *)s
{
    s = [s stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    NSRange r = [s rangeOfString:@"^https://[A-Za-z0-9.-]+/g/[A-Z2-9]{16}" options:NSRegularExpressionSearch];
    return (r.location == NSNotFound) ? nil : [s substringWithRange:r];
}

+ (void)setLink:(NSString *)link
{
    if (![link isEqualToString:self.link ?: @""])
        [NSUserDefaults.standardUserDefaults removeObjectForKey:@"scoresLast"];
    [NSUserDefaults.standardUserDefaults setObject:(link ?: @"") forKey:@"scoresLink"];
    ppb_scores_pending(NULL);
}

/* done, on the main thread: nil, or why it did not work. The scores of the last
   time that did are used then. */
+ (void)sync:(NSString *)image done:(void (^)(NSString *problem))done
{
    NSString *link = self.link;
    if (!link || !image) {
        if (done)
            done(nil);
        return;
    }
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        const size_t   sz  = 128 * 1024;
        NSMutableData *buf = [NSMutableData dataWithLength:sz];
        const int      n   = ppb_scores_export(image.fileSystemRepresentation, buf.mutableBytes, sz);
        NSURLSessionConfiguration *cf = NSURLSessionConfiguration.ephemeralSessionConfiguration;
        cf.timeoutIntervalForRequest  = 5;
        cf.timeoutIntervalForResource = 6;
        NSMutableURLRequest *rq = [NSMutableURLRequest requestWithURL:[NSURL URLWithString:[link stringByAppendingString:@"/sync"]]];
        rq.HTTPMethod = @"POST";
        rq.HTTPBody   = (n > 0) ? [NSData dataWithBytes:buf.bytes length:strlen(buf.bytes)] : NSData.data;
        [rq setValue:@"text/plain" forHTTPHeaderField:@"Content-Type"];
        NSURLSession *session = [NSURLSession sessionWithConfiguration:cf];
        [[session dataTaskWithRequest:rq completionHandler:^(NSData *data, NSURLResponse *resp, NSError *err) {
            const NSInteger code = [resp isKindOfClass:NSHTTPURLResponse.class] ? ((NSHTTPURLResponse *) resp).statusCode : 0;
            NSString *text = (code == 200 && data.length < sz) ? [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding] : nil;
            NSString *why  = text ? nil : (code == 404) ? @"That group no longer exists." : @"The score server could not be reached.";
            dispatch_async(dispatch_get_main_queue(), ^{
                if ([link isEqualToString:self.link ?: @""]) {
                    NSUserDefaults *ud = NSUserDefaults.standardUserDefaults;
                    if (text)
                        [ud setObject:text forKey:@"scoresLast"];
                    NSString *use = text ?: [ud stringForKey:@"scoresLast"];
                    if (use)
                        ppb_scores_pending(use.UTF8String);
                }
                if (done)
                    done(why);
            });
        }] resume];
        [session finishTasksAndInvalidate];
    });
}

/* Leaving the game: iOS is asked for the seconds this takes. */
static NSString *playing = nil;
+ (void)setPlaying:(NSString *)image { playing = image; }
+ (void)share { [self sync:playing done:nil]; }
+ (void)send
{
    if (!self.link || !playing)
        return;
    UIApplication *app = UIApplication.sharedApplication;
    __block UIBackgroundTaskIdentifier t = [app beginBackgroundTaskWithExpirationHandler:^{
        [app endBackgroundTask:t];
        t = UIBackgroundTaskInvalid;
    }];
    [self sync:playing done:^(NSString *problem) {
        if (t != UIBackgroundTaskInvalid)
            [app endBackgroundTask:t];
        t = UIBackgroundTaskInvalid;
    }];
}
@end

/* ---- the cabinet ------------------------------------------------------------ */

@interface PictureView : UIView
@end
@implementation PictureView
- (void)send:(NSSet<UITouch *> *)touches down:(BOOL)down
{
    CGPoint p = [touches.anyObject locationInView:self];
    CGSize  s = self.bounds.size;
    if (s.width > 0 && s.height > 0)
        ppb_touch((float) (p.x / s.width), (float) (p.y / s.height), down ? 1 : 0);
}
- (void)touchesBegan:(NSSet<UITouch *> *)t withEvent:(UIEvent *)e { [self send:t down:YES]; }
- (void)touchesMoved:(NSSet<UITouch *> *)t withEvent:(UIEvent *)e { [self send:t down:YES]; }
- (void)touchesEnded:(NSSet<UITouch *> *)t withEvent:(UIEvent *)e { [self send:t down:NO]; }
- (void)touchesCancelled:(NSSet<UITouch *> *)t withEvent:(UIEvent *)e { [self send:t down:NO]; }
@end

@interface CabinetVC : UIViewController
@end
@implementation CabinetVC {
    PictureView   *_pic;
    UIStackView   *_bar;
    UILabel       *_speed;
    CADisplayLink *_link;
    NSTimer       *_share;
    unsigned       _seq;
    int            _ticks;
}

- (UIButton *)button:(NSString *)title action:(SEL)sel
{
    UIButton *b = [UIButton buttonWithType:UIButtonTypeSystem];
    [b setTitle:title forState:UIControlStateNormal];
    b.titleLabel.font = [UIFont boldSystemFontOfSize:16];
    b.tintColor       = UIColor.whiteColor;
    [b addTarget:self action:sel forControlEvents:UIControlEventTouchUpInside];
    return b;
}

- (void)viewDidLoad
{
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.blackColor;

    _pic = [PictureView new];
    _pic.backgroundColor               = UIColor.blackColor;
    _pic.multipleTouchEnabled          = NO;
    _pic.layer.contentsGravity         = kCAGravityResize;
    _pic.layer.magnificationFilter     = kCAFilterLinear;
    [self.view addSubview:_pic];

    _speed           = [UILabel new];
    _speed.textColor = UIColor.lightGrayColor;
    _speed.font      = [UIFont monospacedDigitSystemFontOfSize:13 weight:UIFontWeightRegular];
    _speed.text      = @"";

    _bar = [[UIStackView alloc] initWithArrangedSubviews:@[
        [self button:@"Manager" action:@selector(back)],
        [self button:@"Credit" action:@selector(credit)],
        [self button:@"Setup" action:@selector(setup)],
        [self button:@"Reset" action:@selector(reset)],
        _speed
    ]];
    _bar.axis         = UILayoutConstraintAxisHorizontal;
    _bar.distribution = UIStackViewDistributionEqualSpacing;
    _bar.alignment    = UIStackViewAlignmentCenter;
    [self.view addSubview:_bar];
}

/* The picture is 4:3 and centred on the screen itself, left to right: some
   screens keep a wide strip free on one side only, which would push it off
   centre.  The buttons go beside it where the screen is wide enough for that
   (a phone held sideways), below it otherwise. */
- (void)viewDidLayoutSubviews
{
    [super viewDidLayoutSubviews];
    const UIEdgeInsets in = self.view.safeAreaInsets;
    const CGRect  all  = self.view.bounds;
    const CGFloat top  = in.top, H = all.size.height - in.top - in.bottom;
    const CGFloat barH = 44, barW = 96, edge = 4;

    /* buttons below */
    CGFloat hA = H - barH, wA = hA * 4 / 3;
    if (wA > all.size.width - 2 * edge) {
        wA = all.size.width - 2 * edge;
        hA = wA * 3 / 4;
    }
    /* buttons beside, if a column fits between the picture and the usable right edge */
    const CGFloat wB   = H * 4 / 3;
    const BOOL    side = ((all.size.width - wB) / 2 - in.right >= barW) && (wB > wA);

    if (side) {
        _pic.frame = CGRectMake(CGRectGetMidX(all) - wB / 2, top, wB, H);
        _bar.axis  = UILayoutConstraintAxisVertical;
        _bar.frame = CGRectMake(CGRectGetMaxX(_pic.frame) + 8, top + 12, barW - 8, H - 24);
    } else {
        const CGFloat y = top + (H - hA - barH) / 2;
        _pic.frame = CGRectMake(CGRectGetMidX(all) - wA / 2, y, wA, hA);
        _bar.axis  = UILayoutConstraintAxisHorizontal;
        _bar.frame = CGRectMake(CGRectGetMinX(_pic.frame) + 12, y + hA, wA - 24, barH);
    }
}

- (BOOL)prefersStatusBarHidden { return YES; }
- (BOOL)prefersHomeIndicatorAutoHidden { return YES; }
- (UIRectEdge)preferredScreenEdgesDeferringSystemGestures { return UIRectEdgeAll; }

- (void)viewWillAppear:(BOOL)animated
{
    [super viewWillAppear:animated];
    [self.navigationController setNavigationBarHidden:YES animated:animated];
    UIApplication.sharedApplication.idleTimerDisabled = YES;
    _link = [CADisplayLink displayLinkWithTarget:self selector:@selector(tick)];
    [_link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
    ppb_pause(0);
    _share = [NSTimer scheduledTimerWithTimeInterval:15 repeats:YES block:^(NSTimer *t) {
        if (UIApplication.sharedApplication.applicationState == UIApplicationStateActive)
            [Scores share];
    }];
}

- (void)viewWillDisappear:(BOOL)animated
{
    [super viewWillDisappear:animated];
    [_share invalidate];
    _share = nil;
    [_link invalidate];
    _link = nil;
    UIApplication.sharedApplication.idleTimerDisabled = NO;
    [self.navigationController setNavigationBarHidden:NO animated:animated];
    ppb_pause(1);
    [Scores send];
}

/* Each screen refresh: if the cabinet finished a frame, show it. */
- (void)tick
{
    const uint32_t *px;
    int             w, h;
    if (ppb_frame_lock(&_seq, &px, &w, &h)) {
        NSData *data = [NSData dataWithBytes:px length:(NSUInteger) w * (NSUInteger) h * 4];
        ppb_frame_unlock();
        CGDataProviderRef prov  = CGDataProviderCreateWithCFData((__bridge CFDataRef) data);
        CGColorSpaceRef   space = CGColorSpaceCreateDeviceRGB();
        CGImageRef        img   = CGImageCreate((size_t) w, (size_t) h, 8, 32, (size_t) w * 4, space,
                                                kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little, prov, NULL, false,
                                                kCGRenderingIntentDefault);
        _pic.layer.contents = (__bridge id) img;
        CGImageRelease(img);
        CGColorSpaceRelease(space);
        CGDataProviderRelease(prov);
    }
    if (++_ticks >= 30) {
        _ticks      = 0;
        _speed.text = [NSString stringWithFormat:@"%d%%", ppb_speed()];
    }
}

- (void)back { [self.navigationController popViewControllerAnimated:YES]; }
- (void)credit { ppb_pulse(3); } /* FWIO_LINE_COIN4: 1.00 EUR */
- (void)setup { ppb_pulse(6); }  /* FWIO_LINE_SETUP */
- (void)reset
{
    UIAlertController *a = [UIAlertController alertControllerWithTitle:@"Restart the cabinet?" message:nil
                                                        preferredStyle:UIAlertControllerStyleAlert];
    [a addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:nil]];
    [a addAction:[UIAlertAction actionWithTitle:@"Restart" style:UIAlertActionStyleDestructive
                                        handler:^(UIAlertAction *x) { ppb_hard_reset(); }]];
    [self presentViewController:a animated:YES completion:nil];
}
@end

/* ---- the Machine Manager ---------------------------------------------------- */

@interface ManagerVC : UITableViewController <UIDocumentPickerDelegate>
@end
@implementation ManagerVC {
    NSMutableArray<NSDictionary *> *_images; /* path, label, note, ok */
}

- (void)viewDidLoad
{
    [super viewDidLoad];
    self.title = @"PeepeeBox";
    self.navigationItem.rightBarButtonItems = @[
        [[UIBarButtonItem alloc] initWithTitle:@"Import" style:UIBarButtonItemStylePlain target:self action:@selector(import)],
        [[UIBarButtonItem alloc] initWithTitle:@"Scores" style:UIBarButtonItemStylePlain target:self action:@selector(scores)]
    ];
    self.navigationItem.leftBarButtonItem = [[UIBarButtonItem alloc] initWithBarButtonSystemItem:UIBarButtonSystemItemRefresh
                                                                                          target:self
                                                                                          action:@selector(scan)];
}

- (void)viewWillAppear:(BOOL)animated
{
    [super viewWillAppear:animated];
    [self scan];
}

- (void)scan
{
    _images = [NSMutableArray new];
    NSArray<NSString *> *names = [NSFileManager.defaultManager contentsOfDirectoryAtPath:DocsDir() error:nil];
    for (NSString *n in [names sortedArrayUsingSelector:@selector(caseInsensitiveCompare:)]) {
        if (![n.pathExtension.lowercaseString isEqualToString:@"img"])
            continue;
        NSString *path       = [DocsDir() stringByAppendingPathComponent:n];
        char      label[160] = "", note[200] = "";
        int       ok         = ppb_identify(path.fileSystemRepresentation, label, sizeof(label), note, sizeof(note));
        [_images addObject:@{
            @"path" : path,
            @"label" : label[0] ? @(label) : n,
            @"note" : note[0] ? [NSString stringWithFormat:@"%@ - %s", n, note] : n,
            @"ok" : @(ok)
        }];
    }
    [self.tableView reloadData];
}

- (NSInteger)tableView:(UITableView *)tv numberOfRowsInSection:(NSInteger)s { return (NSInteger) MAX(_images.count, 1); }

- (UITableViewCell *)tableView:(UITableView *)tv cellForRowAtIndexPath:(NSIndexPath *)ip
{
    UITableViewCell *c = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:nil];
    if (_images.count == 0) {
        c.textLabel.text       = @"No images yet";
        c.detailTextLabel.text = @"Tap Import and pick a HardDisk.img, or copy one into this app's folder in Files.";
        c.detailTextLabel.numberOfLines = 0;
        c.selectionStyle       = UITableViewCellSelectionStyleNone;
        return c;
    }
    NSDictionary *d        = _images[(NSUInteger) ip.row];
    c.textLabel.text       = d[@"label"];
    c.detailTextLabel.text = d[@"note"];
    c.accessoryType        = [d[@"ok"] boolValue] ? UITableViewCellAccessoryDisclosureIndicator : UITableViewCellAccessoryNone;
    return c;
}

- (void)tableView:(UITableView *)tv didSelectRowAtIndexPath:(NSIndexPath *)ip
{
    [tv deselectRowAtIndexPath:ip animated:YES];
    if (_images.count == 0)
        return;
    NSDictionary *d = _images[(NSUInteger) ip.row];
    if (![d[@"ok"] boolValue])
        return;
    /* Everybody's scores first (a few seconds at most), then the cabinet. */
    tv.userInteractionEnabled = NO;
    self.navigationItem.prompt = Scores.link ? @"Getting the shared scores..." : nil;
    [Scores sync:d[@"path"] done:^(NSString *problem) {
        tv.userInteractionEnabled = YES;
        self.navigationItem.prompt = nil;
        [Scores setPlaying:d[@"path"]];
        ppb_select([d[@"path"] fileSystemRepresentation]);
        if (!ppb_is_running())
            ppb_start();
        [self.navigationController pushViewController:[CabinetVC new] animated:YES];
    }];
}

/* The group's link: paste it, look at the leaderboard, or stop sharing. */
- (void)scores
{
    UIAlertController *a = [UIAlertController alertControllerWithTitle:@"Shared scores"
        message:@"Paste the link of your group's score page. Your scores and the names typed with them are sent there each time you play."
        preferredStyle:UIAlertControllerStyleAlert];
    [a addTextFieldWithConfigurationHandler:^(UITextField *f) {
        f.text            = Scores.link;
        f.placeholder     = @"https://.../g/...";
        f.keyboardType    = UIKeyboardTypeURL;
        f.clearButtonMode = UITextFieldViewModeAlways;
        f.autocorrectionType     = UITextAutocorrectionTypeNo;
        f.autocapitalizationType = UITextAutocapitalizationTypeNone;
    }];
    __weak UIAlertController *wa = a;
    [a addAction:[UIAlertAction actionWithTitle:@"Save" style:UIAlertActionStyleDefault handler:^(UIAlertAction *x) {
        NSString *s = wa.textFields.firstObject.text ?: @"", *l = [Scores clean:s];
        if (l) {
            [Scores setLink:l];
            [Scores sync:(self->_images.count ? self->_images[0][@"path"] : nil) done:^(NSString *p) {
                [self tell:p ?: @"Connected. Your scores are shared from now on."];
            }];
        } else if (s.length == 0)
            [Scores setLink:nil];
        else
            [self tell:@"That is not a score page link. It looks like https://.../g/ and 16 letters and digits."];
    }]];
    if (Scores.link)
        [a addAction:[UIAlertAction actionWithTitle:@"Open the leaderboard" style:UIAlertActionStyleDefault handler:^(UIAlertAction *x) {
            [UIApplication.sharedApplication openURL:[NSURL URLWithString:Scores.link] options:@{} completionHandler:nil];
        }]];
    [a addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:nil]];
    [self presentViewController:a animated:YES completion:nil];
}

- (void)tell:(NSString *)s
{
    UIAlertController *a = [UIAlertController alertControllerWithTitle:@"Shared scores" message:s preferredStyle:UIAlertControllerStyleAlert];
    [a addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
    [self presentViewController:a animated:YES completion:nil];
}

- (BOOL)tableView:(UITableView *)tv canEditRowAtIndexPath:(NSIndexPath *)ip { return (_images.count > 0) && !ppb_is_running(); }

- (void)tableView:(UITableView *)tv commitEditingStyle:(UITableViewCellEditingStyle)style forRowAtIndexPath:(NSIndexPath *)ip
{
    if (style != UITableViewCellEditingStyleDelete)
        return;
    [NSFileManager.defaultManager removeItemAtPath:_images[(NSUInteger) ip.row][@"path"] error:nil];
    [self scan];
}

- (void)import
{
    UIDocumentPickerViewController *p = [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:@[ UTTypeData ]
                                                                                                    asCopy:YES];
    p.delegate = self;
    [self presentViewController:p animated:YES completion:nil];
}

/* asCopy: the picker hands over a temporary copy; move it into Documents under
   a name of its own. */
- (void)documentPicker:(UIDocumentPickerViewController *)c didPickDocumentsAtURLs:(NSArray<NSURL *> *)urls
{
    NSFileManager *fm = NSFileManager.defaultManager;
    for (NSURL *u in urls) {
        NSString *base = u.lastPathComponent.stringByDeletingPathExtension;
        NSString *dst  = [DocsDir() stringByAppendingPathComponent:[base stringByAppendingPathExtension:@"img"]];
        for (int i = 2; [fm fileExistsAtPath:dst]; i++)
            dst = [DocsDir() stringByAppendingPathComponent:[NSString stringWithFormat:@"%@-%d.img", base, i]];
        NSError *err = nil;
        if (![fm moveItemAtPath:u.path toPath:dst error:&err])
            [fm copyItemAtPath:u.path toPath:dst error:&err];
    }
    [self scan];
}
@end

/* ---- the app ---------------------------------------------------------------- */

static int ppb_rc = 0; /* what ppb_init said */

@interface AppDelegate : UIResponder <UIApplicationDelegate>
@end
@implementation AppDelegate
- (BOOL)application:(UIApplication *)app didFinishLaunchingWithOptions:(NSDictionary *)opts
{
    SeedDocs();
    ppb_rc = ppb_init(DocsDir().fileSystemRepresentation);
    return YES;
}
- (UISceneConfiguration *)application:(UIApplication *)app
    configurationForConnectingSceneSession:(UISceneSession *)session
                                   options:(UISceneConnectionOptions *)options
{
    UISceneConfiguration *c = [[UISceneConfiguration alloc] initWithName:@"Default" sessionRole:session.role];
    c.delegateClass = NSClassFromString(@"SceneDelegate");
    return c;
}
@end

/* The one window (the scene-based life cycle, required from the iOS 27 SDK). */
@interface SceneDelegate : UIResponder <UIWindowSceneDelegate>
@property (strong, nonatomic) UIWindow *window;
@end
@implementation SceneDelegate
- (void)scene:(UIScene *)scene willConnectToSession:(UISceneSession *)session options:(UISceneConnectionOptions *)options
{
    if (![scene isKindOfClass:UIWindowScene.class])
        return;
    self.window = [[UIWindow alloc] initWithWindowScene:(UIWindowScene *) scene];
    UINavigationController *nav = [[UINavigationController alloc] initWithRootViewController:[ManagerVC new]];
    nav.overrideUserInterfaceStyle = UIUserInterfaceStyleDark;
    self.window.rootViewController = nav;
    [self.window makeKeyAndVisible];

    if (ppb_rc != 0) {
        UIAlertController *a = [UIAlertController
            alertControllerWithTitle:@"The emulator did not start"
                             message:(ppb_rc == 2) ? @"The cabinet's ROM files are missing from the app." : @"pc_init failed."
                      preferredStyle:UIAlertControllerStyleAlert];
        [a addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
        dispatch_async(dispatch_get_main_queue(), ^{ [nav presentViewController:a animated:YES completion:nil]; });
    }
}
- (void)sceneDidEnterBackground:(UIScene *)scene
{
    if (ppb_is_running()) {
        ppb_pause(1);
        [Scores send];
    }
}
- (void)sceneWillEnterForeground:(UIScene *)scene
{
    UINavigationController *nav = (UINavigationController *) self.window.rootViewController;
    if (ppb_is_running() && [nav.topViewController isKindOfClass:CabinetVC.class])
        ppb_pause(0);
}
@end

int main(int argc, char *argv[])
{
    @autoreleasepool {
        return UIApplicationMain(argc, argv, nil, NSStringFromClass(AppDelegate.class));
    }
}
