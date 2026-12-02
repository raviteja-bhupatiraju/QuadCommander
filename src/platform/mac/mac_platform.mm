// NOT COMPILED ON THIS HOST (macOS only): written against Foundation/AppKit, untested.
#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <unistd.h>

#include <algorithm>

#include "mac_internal.hpp"
#include "qc/platform/command_template.hpp"
#include "qc/platform/mime.hpp"
#include "qc/platform/process.hpp"

namespace qc {
namespace fs = std::filesystem;
namespace {

NSString* ns(const std::string& s) { return [NSString stringWithUTF8String:s.c_str()]; }
NSURL* url_of(const fs::path& p) { return [NSURL fileURLWithPath:ns(p.string())]; }
std::string str(NSString* s) { return s ? std::string([s UTF8String]) : std::string(); }

fs::path search_path(NSSearchPathDirectory dir, const fs::path& fallback) {
    NSArray<NSString*>* found = NSSearchPathForDirectoriesInDomains(dir, NSUserDomainMask, YES);
    return found.count ? fs::path(str(found[0])) : fallback;
}

std::error_code from_nserror(NSError* e) {
    return e ? std::error_code(static_cast<int>(e.code), std::generic_category()) : std::make_error_code(std::errc::io_error);
}

// Rasterises an NSImage into straight RGBA at the requested size.
std::optional<IconImage> rasterize(NSImage* image, int size_px) {
    NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
                                                                    pixelsWide:size_px
                                                                    pixelsHigh:size_px
                                                                 bitsPerSample:8
                                                               samplesPerPixel:4
                                                                      hasAlpha:YES
                                                                      isPlanar:NO
                                                                colorSpaceName:NSDeviceRGBColorSpace
                                                                   bytesPerRow:size_px * 4
                                                                  bitsPerPixel:32];
    if (!rep) return std::nullopt;
    [NSGraphicsContext saveGraphicsState];
    [NSGraphicsContext setCurrentContext:[NSGraphicsContext graphicsContextWithBitmapImageRep:rep]];
    [image drawInRect:NSMakeRect(0, 0, size_px, size_px) fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1.0];
    [NSGraphicsContext restoreGraphicsState];
    // NSBitmapImageRep stores premultiplied alpha; convert to straight alpha for consumers.
    IconImage img{size_px, size_px, std::vector<std::uint8_t>(rep.bitmapData, rep.bitmapData + static_cast<std::size_t>(size_px) * size_px * 4)};
    for (std::size_t i = 0; i < img.rgba.size(); i += 4) {
        const unsigned a = img.rgba[i + 3];
        if (a == 0 || a == 255) continue;
        for (std::size_t c = 0; c < 3; ++c) img.rgba[i + c] = static_cast<std::uint8_t>(std::min(255u, img.rgba[i + c] * 255u / a));
    }
    return img;
}

class MacIcons final : public IconSource {
public:
    std::optional<IconImage> icon_for(const IconKey& key, int size_px) override {
        if (size_px <= 0) return std::nullopt;
        @autoreleasepool {
            NSImage* image = nil;
            switch (key.kind) {
                case IconKey::Kind::Folder:
                    image = [[NSWorkspace sharedWorkspace] iconForContentType:UTTypeFolder];
                    break;
                case IconKey::Kind::GenericFile:
                    image = [[NSWorkspace sharedWorkspace] iconForContentType:UTTypeData];
                    break;
                case IconKey::Kind::Extension: {
                    UTType* type = [UTType typeWithFilenameExtension:ns(key.value)];
                    image = [[NSWorkspace sharedWorkspace] iconForContentType:type ?: UTTypeData];
                    break;
                }
                case IconKey::Kind::Path:
                    image = [[NSWorkspace sharedWorkspace] iconForFile:ns(key.value)];
                    break;
            }
            return image ? rasterize(image, size_px) : std::nullopt;
        }
    }
};

class MacPlatform final : public IPlatform {
public:
    explicit MacPlatform(PlatformOptions o) : terminal_override_(std::move(o.terminal_command)) {
        info_.os_name = "macos";
        info_.supports_cut_in_clipboard = false;  // the pasteboard has no cut flag; Finder uses Option+Cmd+V to move
        info_.single_instance_endpoint = (temp_dir() / ("quadcommander-" + std::to_string(getuid()) + ".sock")).string();
    }

    const PlatformInfo& info() const override { return info_; }
    std::vector<Volume> volumes(bool query_space) const override { return mac::mounted_volumes(query_space); }
    std::expected<SpaceInfo, std::error_code> free_space(const fs::path& p) const override { return mac::space_of(p); }

    KnownFolders known_folders() const override {
        const fs::path home = fs::path(str(NSHomeDirectory()));
        return {home, search_path(NSDesktopDirectory, home / "Desktop"), search_path(NSDocumentDirectory, home / "Documents"),
                search_path(NSDownloadsDirectory, home / "Downloads")};
    }
    fs::path config_dir() const override { return search_path(NSApplicationSupportDirectory, fs::path(str(NSHomeDirectory())) / "Library/Application Support") / "QuadCommander"; }
    fs::path cache_dir() const override { return search_path(NSCachesDirectory, fs::path(str(NSHomeDirectory())) / "Library/Caches") / "QuadCommander"; }
    fs::path temp_dir() const override { return fs::path(str(NSTemporaryDirectory())); }

    std::error_code trash(const fs::path& p) override {
        @autoreleasepool {
            NSError* error = nil;
            // trashItemAtURL moves into the right per-volume .Trash and supports "Put Back".
            const BOOL ok = [[NSFileManager defaultManager] trashItemAtURL:url_of(p) resultingItemURL:nil error:&error];
            return ok ? std::error_code{} : from_nserror(error);
        }
    }

    std::error_code open_default(const fs::path& p) override {
        return spawn_detached({"/usr/bin/open", p.string()}, {});  // `open` handles every file type and app bundle
    }

    // No system-wide list is read on macOS yet: the UI offers "choose an application" instead.
    std::vector<OpenWithApp> open_with_apps(const fs::path&) const override { return {}; }
    std::error_code open_with_app(const fs::path& p, const OpenWithApp& app) override { return open_with(p, app.id); }

    std::error_code open_with(const fs::path& p, std::string_view command) override {
        auto argv = expand_command_template(command, {{"path", p.string()}, {"dir", p.parent_path().string()}});
        if (!argv) return std::make_error_code(std::errc::invalid_argument);
        if (command.find("{path}") == std::string_view::npos) argv->push_back(p.string());
        return spawn_detached(*argv, {});
    }

    std::error_code open_terminal_here(const fs::path& dir) override {
        if (!terminal_override_.empty()) {
            const auto argv = expand_command_template(terminal_override_, {{"dir", dir.string()}});
            return argv ? spawn_detached(*argv, dir) : std::make_error_code(std::errc::invalid_argument);
        }
        return spawn_detached({"/usr/bin/open", "-a", "Terminal", dir.string()}, {});
    }

    std::error_code reveal(const fs::path& p) override {
        @autoreleasepool {
            [[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[ url_of(p) ]];
            return {};
        }
    }

    std::expected<FileAttributes, std::error_code> file_attributes(const fs::path& p) const override {
        return host_file_attributes(p);
    }

    std::error_code fast_copy_file(const fs::path& src, const fs::path& dst, const CopyProgress& progress,
                                   const CancelToken& cancel, const CopyOptions& options) override {
        return qc::fast_copy_file(src, dst, progress, cancel, options);
    }

    // APFS and HFS+ are case-insensitive by default, but case-sensitive variants exist: ask the volume.
    bool is_case_sensitive_fs(const fs::path& p) const override {
        @autoreleasepool {
            NSNumber* value = nil;
            if ([url_of(p) getResourceValue:&value forKey:NSURLVolumeSupportsCaseSensitiveNamesKey error:nil] && value)
                return value.boolValue;
            return false;
        }
    }

    IconSource& icons() override { return icons_; }

    std::string content_type_for(const fs::path& p) const override {
        @autoreleasepool {
            UTType* type = [UTType typeWithFilenameExtension:ns(p.extension().string().substr(p.has_extension() ? 1 : 0))];
            return type.preferredMIMEType ? str(type.preferredMIMEType) : "application/octet-stream";
        }
    }

    std::string type_description(std::string_view ext) const override {
        @autoreleasepool {
            UTType* type = ext.empty() ? nil : [UTType typeWithFilenameExtension:ns(std::string(ext))];
            if (type.localizedDescription) return str(type.localizedDescription);
        }
        return ext.empty() ? "File" : std::string(ext) + " file";
    }

private:
    std::string terminal_override_;
    PlatformInfo info_;
    MacIcons icons_;
};

}  // namespace

std::unique_ptr<IPlatform> make_platform(PlatformOptions options) {
    return std::make_unique<MacPlatform>(std::move(options));
}

}  // namespace qc
