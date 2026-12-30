#include "file_picker.h"
#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

@interface SacredFilePickerDelegate : NSObject <NSOpenSavePanelDelegate> {
@public
    NSPopUpButton* choices;
    NSTextField* custom;
    NSTextField* customLabel;
}
- (void)choiceChanged:(id)sender;
- (NSString*)selectedValue;
@end

@implementation SacredFilePickerDelegate
- (void)choiceChanged:(id)sender {
    (void)sender;
    const BOOL other = choices.selectedItem.tag == -1;
    custom.hidden = !other;
    customLabel.hidden = !other;
    if (other) {
        [custom.window makeFirstResponder:custom];
    }
}
- (NSString*)selectedValue {
    return choices.selectedItem.tag == -1 ? custom.stringValue : choices.selectedItem.representedObject;
}
- (BOOL)panel:(id)sender validateURL:(NSURL*)url error:(NSError**)error {
    (void)sender;
    (void)url;
    if ([[self selectedValue] stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet].length) {
        return YES;
    }

    if (error) {
        *error = [NSError errorWithDomain:@"io.github.sacred-native.FilePicker" code:1
                                userInfo:@{NSLocalizedDescriptionKey : @"Choose a language for this file."}];
    }

    return NO;
}
@end

namespace sacred {
namespace {
NSString* text(const std::string& value) {
    return [NSString stringWithUTF8String:value.c_str()];
}
}

FilePickerResult pick_file(const FilePickerRequest& request) {
    @autoreleasepool {
        NSOpenPanel* panel = [NSOpenPanel openPanel];
        panel.title = text(request.title);
        panel.canChooseFiles = YES;
        panel.canChooseDirectories = NO;
        panel.allowsMultipleSelection = NO;
        panel.allowsOtherFileTypes = NO;
        if (UTType* type = [UTType typeWithFilenameExtension:text(request.extension)]) {
            panel.allowedContentTypes = @[type];
        }

        if (!request.directory.empty()) {
            panel.directoryURL = [NSURL fileURLWithPath:text(request.directory.string()) isDirectory:YES];
        }

        SacredFilePickerDelegate* delegate = nil;
        if (!request.choices.empty()) {
            delegate = [[SacredFilePickerDelegate alloc] init];
            NSView* accessory = [[[NSView alloc] initWithFrame:NSMakeRect(0, 0, 430, 76)] autorelease];
            NSTextField* label = [NSTextField labelWithString:text(request.choice_label)];
            label.frame = NSMakeRect(0, 44, 94, 24);
            [accessory addSubview:label];
            delegate->choices = [[[NSPopUpButton alloc] initWithFrame:NSMakeRect(100, 40, 320, 28)
                                                          pullsDown:NO] autorelease];
            [delegate->choices addItemWithTitle:@"Choose language"];
            for (const auto& choice : request.choices) {
                [delegate->choices addItemWithTitle:text(choice.second)];
                delegate->choices.lastItem.representedObject = text(choice.first);
            }

            [delegate->choices addItemWithTitle:@"Other..."];
            delegate->choices.lastItem.tag = -1;
            delegate->choices.target = delegate;
            delegate->choices.action = @selector(choiceChanged:);
            [accessory addSubview:delegate->choices];
            delegate->customLabel = [NSTextField labelWithString:@"Code"];
            delegate->customLabel.frame = NSMakeRect(0, 8, 94, 24);
            delegate->customLabel.hidden = YES;
            [accessory addSubview:delegate->customLabel];
            delegate->custom = [[[NSTextField alloc] initWithFrame:NSMakeRect(100, 8, 320, 24)] autorelease];
            delegate->custom.placeholderString = @"Language code, e.g. PT-BR";
            delegate->custom.hidden = YES;
            [accessory addSubview:delegate->custom];
            panel.accessoryView = accessory;
            panel.accessoryViewDisclosed = YES;
            panel.delegate = delegate;
            panel.message = @"Choose the file and select its language below.";
        }

        FilePickerResult result;
        if ([panel runModal] == NSModalResponseOK && panel.URL) {
            result.file = panel.URL.fileSystemRepresentation;
            if (delegate) {
                result.choice = [delegate selectedValue].UTF8String;
            }
        }

        panel.delegate = nil;
        panel.accessoryView = nil;
        [delegate release];
        return result;
    }
}
}
