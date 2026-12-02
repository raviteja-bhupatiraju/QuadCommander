#include <doctest/doctest.h>

#include "qc/platform/path_rules.hpp"

using namespace qc;

TEST_CASE("filename validation per OS") {
    CHECK(validate_filename("ok.txt", OsKind::Linux) == std::nullopt);
    CHECK(validate_filename("", OsKind::Linux) == "name.empty");
    CHECK(validate_filename("..", OsKind::Linux) == "name.dot");
    CHECK(validate_filename("a/b", OsKind::Linux) == "name.invalid_char");
    CHECK(validate_filename(std::string(255, 'a'), OsKind::Linux) == std::nullopt);
    CHECK(validate_filename(std::string(256, 'a'), OsKind::Linux) == "name.too_long");
    CHECK(validate_filename("a:b*?", OsKind::Linux) == std::nullopt);

    CHECK(validate_filename("a:b", OsKind::MacOS) == "name.invalid_char");
    CHECK(validate_filename("a*b", OsKind::MacOS) == std::nullopt);

    CHECK(validate_filename("a<b", OsKind::Windows) == "name.invalid_char");
    CHECK(validate_filename("a|b", OsKind::Windows) == "name.invalid_char");
    CHECK(validate_filename("a\tb", OsKind::Windows) == "name.invalid_char");
    CHECK(validate_filename("name.", OsKind::Windows) == "name.trailing_dot_or_space");
    CHECK(validate_filename("name ", OsKind::Windows) == "name.trailing_dot_or_space");
    CHECK(validate_filename("con", OsKind::Windows) == "name.reserved_device");
    CHECK(validate_filename("NUL.txt", OsKind::Windows) == "name.reserved_device");
    CHECK(validate_filename("com1", OsKind::Windows) == "name.reserved_device");
    CHECK(validate_filename("COM0", OsKind::Windows) == std::nullopt);
    CHECK(validate_filename("console", OsKind::Windows) == std::nullopt);
    CHECK(validate_filename(std::string(255, 'a'), OsKind::Windows) == std::nullopt);
    CHECK(validate_filename(std::string(256, 'a'), OsKind::Windows) == "name.too_long");
    // 128 two-byte characters = 128 UTF-16 units: fine on Windows, 256 bytes: too long elsewhere.
    std::string wide;
    for (int i = 0; i < 128; ++i) wide += "\xC3\xA4";
    CHECK(validate_filename(wide, OsKind::Windows) == std::nullopt);
    CHECK(validate_filename(wide, OsKind::Linux) == "name.too_long");
}

TEST_CASE("compare keys per OS") {
    CHECK_FALSE(same_path_key("/a/File", "/a/file", OsKind::Linux));
    CHECK(same_path_key("C:\\Dir\\File", "c:/dir/FILE", OsKind::Windows));
    CHECK(same_path_key("\\\\?\\C:\\x", "C:\\X", OsKind::Windows));
    CHECK(normalize_for_compare("\\\\?\\UNC\\srv\\s", OsKind::Windows) == "//srv/s");
    CHECK(same_path_key("/\xC3\x89t\xC3\xA9", "/\xC3\xA9T\xC3\x89", OsKind::Windows));
    CHECK(same_path_key("/\xD0\x9F\xD1\x80", "/\xD0\xBF\xD0\xA0", OsKind::Windows));
}

TEST_CASE("macOS compare ignores NFC/NFD and case") {
    const std::string nfc = "/caf\xC3\xA9";
    const std::string nfd = "/cafe\xCC\x81";
    CHECK_FALSE(same_path_key(nfc, nfd, OsKind::Linux));
    CHECK(same_path_key(nfc, nfd, OsKind::MacOS));
    CHECK(same_path_key("/\xC5\x81", "/\xC5\x82", OsKind::MacOS));
    CHECK(same_path_key("/CAF\xC3\x89", nfd, OsKind::MacOS));
    CHECK_FALSE(same_path_key("/cafe", nfc, OsKind::MacOS));
}

TEST_CASE("limited NFC/NFD") {
    CHECK(to_nfd_limited("\xC3\xA5") == "a\xCC\x8A");
    CHECK(to_nfc_limited("a\xCC\x8A") == "\xC3\xA5");
    CHECK(to_nfc_limited(to_nfd_limited("\xC4\x8C\xC5\xBE\xC3\xBF")) == "\xC4\x8C\xC5\xBE\xC3\xBF");
    CHECK(to_nfd_limited("plain") == "plain");
    CHECK(to_nfd_limited("\xFF\xFE") == "\xFF\xFE");  // invalid UTF-8 passes through
    CHECK(to_nfc_limited("e\xCC\x81\xCC\x81") == "\xC3\xA9\xCC\x81");  // extra marks stay
}

TEST_CASE("case sensitivity defaults") {
    CHECK(default_case_sensitive(OsKind::Linux));
    CHECK_FALSE(default_case_sensitive(OsKind::Windows));
    CHECK_FALSE(default_case_sensitive(OsKind::MacOS));
    CHECK(fs_type_case_sensitive("ext4", OsKind::Linux));
    CHECK_FALSE(fs_type_case_sensitive("vfat", OsKind::Linux));
    CHECK_FALSE(fs_type_case_sensitive("9p", OsKind::Linux));
    CHECK_FALSE(fs_type_case_sensitive("NTFS", OsKind::Linux));
}

TEST_CASE("network paths") {
    CHECK(is_network_path("\\\\server\\share"));
    CHECK(is_network_path("//server/share"));
    CHECK(is_network_path("\\\\?\\UNC\\server\\share"));
    CHECK(is_network_path("smb://host/x"));
    CHECK(is_network_path("SFTP://host/x"));
    CHECK_FALSE(is_network_path("\\\\?\\C:\\x"));
    CHECK_FALSE(is_network_path("/mnt/data"));
    CHECK_FALSE(is_network_path("///triple"));
}

TEST_CASE("long path helper") {
    CHECK(to_long_path("C:\\a\\b") == "\\\\?\\C:\\a\\b");
    CHECK(to_long_path("C:/a/b") == "\\\\?\\C:\\a\\b");
    CHECK(to_long_path("\\\\srv\\sh\\x") == "\\\\?\\UNC\\srv\\sh\\x");
    CHECK(to_long_path("\\\\?\\C:\\a") == "\\\\?\\C:\\a");
    CHECK(to_long_path("rel\\path") == "rel\\path");
    CHECK(strip_long_path_prefix("\\\\?\\C:\\a") == "C:\\a");
    CHECK(strip_long_path_prefix("\\\\?\\UNC\\s\\x") == "\\\\s\\x");
    CHECK(strip_long_path_prefix("C:\\a") == "C:\\a");
}
