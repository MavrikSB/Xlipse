// SPDX-License-Identifier: GPL-3.0-or-later

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../../guest/installer/adhoc_sign.h"
#include "../../kernel/codesign_parse.h"

namespace cp = idroid::trap::codesign_parse;

static int failures;

static void check(bool ok, const char* what) {
  printf("%s %s\n", ok ? "ok" : "FAIL", what);
  if (!ok) ++failures;
}

static void put_le32(uint8_t* p, uint32_t v) { memcpy(p, &v, 4); }
static void put_le64(uint8_t* p, uint64_t v) { memcpy(p, &v, 8); }

static bool build_macho_cpu(const char* path, uint32_t cputype) {
  const uint64_t kPage = 0x4000;
  std::vector<uint8_t> f(kPage, 0);
  uint8_t* h = f.data();
  put_le32(h + 0, 0xFEEDFACFu);
  put_le32(h + 4, cputype);
  put_le32(h + 8, 0);
  put_le32(h + 12, 2);
  put_le32(h + 16, 2);
  put_le32(h + 20, 2 * 72);
  put_le32(h + 24, 0x00200000u);
  uint8_t* c = h + 32;
  auto seg = [&](const char* name, uint64_t vmaddr, uint64_t vmsize, uint64_t fileoff,
                 uint64_t filesize, uint32_t prot) {
    put_le32(c + 0, 0x19);
    put_le32(c + 4, 72);
    memcpy(c + 8, name, strlen(name));
    put_le64(c + 24, vmaddr);
    put_le64(c + 32, vmsize);
    put_le64(c + 40, fileoff);
    put_le64(c + 48, filesize);
    put_le32(c + 56, prot);
    put_le32(c + 60, prot);
    c += 72;
  };
  seg("__TEXT", 0x100000000ull, kPage, 0, kPage, 5);
  seg("__LINKEDIT", 0x100000000ull + kPage, 0, kPage, 0, 1);
  FILE* out = fopen(path, "wb");
  if (!out) return false;
  bool ok = fwrite(f.data(), 1, f.size(), out) == f.size();
  fclose(out);
  return ok;
}

static bool build_macho(const char* path) { return build_macho_cpu(path, 0x0100000Cu); }

static const char* kAppEnts =
    "<plist version=\"1.0\"><dict>"
    "<key>application-identifier</key><string>EVILTEAM.com.example.app</string>"
    "<key>com.apple.security.application-groups</key>"
    "<array><string>group.com.example.shared</string></array>"
    "<key>keychain-access-groups</key><array><string>EVILTEAM.com.example.app</string></array>"
    "<key>com.apple.private.security.no-sandbox</key><true/>"
    "</dict></plist>";

static const char* kInstalledEnts =
    "<plist version=\"1.0\"><dict>"
    "<key>application-identifier</key><string>EVILTEAM.com.example.app</string>"
    "<key>com.apple.security.application-groups</key>"
    "<array><string>group.com.example.installed</string></array>"
    "<key>keychain-access-groups</key><array><string>EVILTEAM.com.example.app</string></array>"
    "<key>com.apple.private.security.no-sandbox</key><true/>"
    "</dict></plist>";

static const char* kInstallerEnts =
    "<plist version=\"1.0\"><dict>"
    "<key>application-identifier</key><string>IDROIDAPPS.com.example.app</string>"
    "<key>com.apple.developer.team-identifier</key><string>IDROIDAPPS</string>"
    "<key>keychain-access-groups</key><array><string>IDROIDAPPS.shared.keychain</string></array>"
    "</dict></plist>";

static const char* kIncomingEnts =
    "<plist version=\"1.0\"><dict>"
    "<key>application-identifier</key><string>ATTACKER.com.example.app</string>"
    "<key>com.apple.security.application-groups</key>"
    "<array><string>group.com.example.payload</string></array>"
    "<key>keychain-access-groups</key><array><string>ATTACKER.com.example.app</string></array>"
    "<key>com.apple.private.security.no-sandbox</key><true/>"
    "</dict></plist>";

static bool sign_payload(const char* path, const char* team, const char* ents) {
  remove(path);
  if (!build_macho(path)) return false;
  AdhocSignInfo mine = {"com.example.app", team, reinterpret_cast<const uint8_t*>(ents),
                        strlen(ents), nullptr, 0, false, false};
  return adhoc_sign_file_info(path, &mine) == ADHOC_SIGN_SIGNED;
}

static std::string signed_entitlements(const char* path) {
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return "";
  cp::ParsedSig sig{};
  std::string out;
  if (cp::parse_macho_signature(fd, &sig, false, false) && sig.ents && sig.ents_len > 8) {
    out.assign(reinterpret_cast<const char*>(sig.ents + 8), sig.ents_len - 8);
  }
  cp::free_parsed_sig(&sig);
  close(fd);
  return out;
}

static std::string signed_der_entitlements(const char* path) {
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return "";
  cp::ParsedSig sig{};
  std::string out;
  if (cp::parse_macho_signature(fd, &sig, false, false) && sig.der && sig.der_len > 8) {
    out.assign(reinterpret_cast<const char*>(sig.der + 8), sig.der_len - 8);
  }
  cp::free_parsed_sig(&sig);
  close(fd);
  return out;
}

static bool contains(const std::string& s, const char* needle) {
  return s.find(needle) != std::string::npos;
}

static std::string install(const char* path, bool replace, const char* installer_ents,
                           size_t installer_ents_len, enum AdhocSignResult* result,
                           const char* app_ents = kAppEnts) {
  remove(path);
  if (!build_macho(path)) return "";
  AdhocSignInfo mine = {"com.example.app", "EVILTEAM", reinterpret_cast<const uint8_t*>(app_ents),
                        strlen(app_ents), nullptr, 0, false, false};
  if (adhoc_sign_file_info(path, &mine) != ADHOC_SIGN_SIGNED) return "";
  AdhocSignInfo installer = {"com.example.app", "IDROIDAPPS",
                             reinterpret_cast<const uint8_t*>(installer_ents), installer_ents_len,
                             nullptr, 0, false, replace};
  *result = adhoc_sign_file_info(path, &installer);
  return signed_entitlements(path);
}

int main() {
  char path[256];
  char payload[256];
  const char* tmp = getenv("TMPDIR");
  if (!tmp || !*tmp) tmp = access("/data/local/tmp", W_OK) == 0 ? "/data/local/tmp" : "/tmp";
  snprintf(path, sizeof path, "%s/adhocsigntest.bin", tmp);
  snprintf(payload, sizeof payload, "%s/adhocsigntest-payload.bin", tmp);

  {
    enum AdhocSignResult r = ADHOC_SIGN_ERROR;
    const std::string kept = install(path, false, kInstallerEnts, strlen(kInstallerEnts), &r);
    printf("  without the flag the installer answers %d (0 skipped, 1 signed)\n", (int)r);
    check(!kept.empty(), "the app's signature is still readable after the install");
    check(contains(kept, "no-sandbox"), "without the flag, the app's own entitlement survives");
    char group[256] = {0};
    check(adhoc_file_entitlement_strings(path, "keychain-access-groups", group, sizeof group) == 1 &&
              !strcmp(group, "EVILTEAM.com.example.app"),
          "an installed app's keychain group can be read back from its executable");
  }
  {
    enum AdhocSignResult r = ADHOC_SIGN_ERROR;
    const std::string replaced = install(path, true, kInstallerEnts, strlen(kInstallerEnts), &r);
    check(r == ADHOC_SIGN_SIGNED, "with the flag, the installer re-signs the executable");
    check(!contains(replaced, "no-sandbox"), "the app's own entitlement is gone");
    check(contains(replaced, "IDROIDAPPS.com.example.app"), "the installer's identifier is there");
    check(contains(replaced, "group.com.example.shared"),
          "the app group the installer was asked to sign in is kept");
    check(contains(replaced, "IDROIDAPPS.shared.keychain"),
          "a new install takes the installer's keychain group");
  }
  {
    enum AdhocSignResult r = ADHOC_SIGN_ERROR;
    const std::string installed = install(path, false, kInstallerEnts, strlen(kInstallerEnts), &r, kInstalledEnts);
    char group[256] = {0};
    if (adhoc_file_entitlement_strings(path, "keychain-access-groups", group, sizeof group) != 1)
      group[0] = 0;
    uint8_t* xml = NULL;
    uint8_t* der = NULL;
    size_t xml_len = 0, der_len = 0;
    bool built = group[0] && adhoc_app_entitlements_with_group("IDROIDAPPS", "com.example.app",
                                                               NULL, group, &xml,
                                                               &xml_len, &der, &der_len);
    const std::string installer_set(xml ? (const char*)xml : "", xml ? xml_len : 0);
    check(!contains(installer_set, "application-groups"),
          "the installer's own set names no application group");
    std::string updated;
    if (built && sign_payload(payload, "ATTACKER", kIncomingEnts)) {
      AdhocSignInfo installer = {"com.example.app", "IDROIDAPPS",
                                 reinterpret_cast<const uint8_t*>(xml), xml_len, nullptr, 0, false,
                                 true};
      r = adhoc_sign_file_info(payload, &installer);
      updated = signed_entitlements(payload);
    }
    free(xml);
    free(der);
    const std::string updated_der = signed_der_entitlements(payload);
    char kept_kc[256] = {0}, kept_ag[256] = {0};
    adhoc_file_entitlement_strings(payload, "keychain-access-groups", kept_kc, sizeof kept_kc);
    adhoc_file_entitlement_strings(payload, "com.apple.security.application-groups", kept_ag,
                                   sizeof kept_ag);
    check(!installed.empty() && built, "an update signs with the group the installed copy had");
    check(r == ADHOC_SIGN_SIGNED, "an update re-signs the executable");
    check(!contains(updated, "no-sandbox"), "and still drops the app's own entitlement");
    check(!strcmp(kept_kc, "EVILTEAM.com.example.app"),
          "an update keeps the keychain group its saved items belong to");
    check(strcmp(kept_kc, "IDROIDAPPS.shared.keychain") != 0,
          "and does not take the installer's keychain group");
    check(strcmp(kept_kc, "ATTACKER.com.example.app") != 0,
          "and not the keychain group the payload declared for itself");
    check(!strcmp(kept_ag, "group.com.example.payload"),
          "an update keeps the application group the payload declares");
    check(contains(updated_der, "EVILTEAM.com.example.app") &&
              contains(updated_der, "group.com.example.payload"),
          "both groups are in the DER form too");
  }
  {
    remove(path);
    if (build_macho(path)) {
      uint8_t* xml = NULL;
      uint8_t* der = NULL;
      size_t xml_len = 0, der_len = 0;
      if (adhoc_app_entitlements("IDROIDAPPS", "com.example.app", &xml, &xml_len, &der, &der_len)) {
        const char* other_xml =
            "<plist version=\"1.0\"><dict>"
            "<key>application-identifier</key><string>IDROIDAPPS.com.example.app</string>"
            "</dict></plist>";
        AdhocSignInfo der_only = {"com.example.app", "IDROIDAPPS",
                                  reinterpret_cast<const uint8_t*>(other_xml), strlen(other_xml), der,
                                  der_len, false, false};
        enum AdhocSignResult r = adhoc_sign_file_info(path, &der_only);
        char group[256] = {0};
        check(r == ADHOC_SIGN_SIGNED &&
                  adhoc_file_entitlement_strings(path, "keychain-access-groups", group,
                                                 sizeof group) == 1 &&
                  !strcmp(group, "IDROIDAPPS.com.example.app"),
              "a key carried only in the DER form is read too");
      }
      free(xml);
      free(der);
    }
  }
  {
    remove(path);
    if (build_macho(path)) {
      enum AdhocSignResult r = ADHOC_SIGN_ERROR;
      install(path, false, kInstallerEnts, strlen(kInstallerEnts), &r);
      FILE* f = fopen(path, "ab");
      std::vector<char> pad(1u << 20, 0);
      for (int i = 0; f && i < 64; ++i) fwrite(pad.data(), 1, pad.size(), f);
      if (f) fclose(f);
      char group[256] = {0};
      check(adhoc_file_entitlement_strings(path, "keychain-access-groups", group, sizeof group) == 1 &&
                !strcmp(group, "EVILTEAM.com.example.app"),
            "a file larger than 64 MiB still gives up its keychain group");
    }
  }
  {
    remove(path);
    if (build_macho_cpu(path, 0x0200000Cu)) {
      check(!adhoc_file_has_arm64(path), "an arm64_32 executable is not one the signer signs");
      AdhocSignInfo sign = {"com.example.app", "IDROIDAPPS",
                            reinterpret_cast<const uint8_t*>(kInstallerEnts),
                            strlen(kInstallerEnts), nullptr, 0, false, true};
      check(adhoc_sign_file_info(path, &sign) == ADHOC_SIGN_SKIPPED,
            "and a companion the signer cannot sign is left as it is");
    }
  }
  {
    remove(path);
    if (build_macho(path)) {
      const char* two =
          "<plist version=\"1.0\"><dict>"
          "<key>application-identifier</key><string>TEAM.com.example.app</string>"
          "<key>keychain-access-groups</key><array>"
          "<string>TEAM.com.example.app</string><string>TEAM.com.example.app.shared</string>"
          "</array></dict></plist>";
      AdhocSignInfo mine = {"com.example.app", "TEAM", reinterpret_cast<const uint8_t*>(two),
                            strlen(two), nullptr, 0, false, false};
      adhoc_sign_file_info(path, &mine);
      uint8_t* xml = NULL;
      uint8_t* der = NULL;
      size_t xml_len = 0, der_len = 0;
      const bool built = adhoc_update_entitlements("IDROIDAPPS", "com.example.app", path, NULL,
                                                   false, &xml, &xml_len, &der, &der_len);
      const std::string text(xml ? reinterpret_cast<const char*>(xml) : "", xml_len);
      struct AdhocPlistVal* dict = NULL;
      char groups[512] = {0};
      adhoc_plist_parse_xml(reinterpret_cast<const uint8_t*>(text.data()), text.size(), &dict);
      const int n = dict ? adhoc_plist_value_strings(
                               adhoc_plist_dict_find(dict, "keychain-access-groups"), groups,
                               sizeof groups)
                         : 0;
      adhoc_plist_free(dict);
      check(built && n == 2 && !strcmp(groups, "TEAM.com.example.app") &&
                !strcmp(groups + strlen(groups) + 1, "TEAM.com.example.app.shared"),
            "an update keeps every keychain group the installed copy had, in order");
      free(xml);
      free(der);
    }
  }
  {
    remove(path);
    if (build_macho(path)) {
      const char* one =
          "<plist version=\"1.0\"><dict>"
          "<key>application-identifier</key><string>TEAM.com.example.app</string>"
          "</dict></plist>";
      AdhocSignInfo mine = {"com.example.app", "TEAM", reinterpret_cast<const uint8_t*>(one),
                            strlen(one), nullptr, 0, false, false};
      adhoc_sign_file_info(path, &mine);
      uint8_t* xml = NULL;
      uint8_t* der = NULL;
      size_t xml_len = 0, der_len = 0;
      const bool built = adhoc_update_entitlements("IDROIDAPPS", "com.example.app", path, NULL,
                                                   false, &xml, &xml_len, &der, &der_len);
      const std::string text(xml ? reinterpret_cast<const char*>(xml) : "", xml_len);
      struct AdhocPlistVal* dict = NULL;
      char groups[512] = {0};
      adhoc_plist_parse_xml(reinterpret_cast<const uint8_t*>(text.data()), text.size(), &dict);
      const int n = dict ? adhoc_plist_value_strings(
                               adhoc_plist_dict_find(dict, "keychain-access-groups"), groups,
                               sizeof groups)
                         : 0;
      adhoc_plist_free(dict);
      check(built && n == 1 && !strcmp(groups, "TEAM.com.example.app"),
            "an installed copy with no group keeps the one its application-identifier names");
      free(xml);
      free(der);
    }
  }
  {
    remove(path);
    if (build_macho(path)) {
      std::string nine =
          "<plist version=\"1.0\"><dict>"
          "<key>application-identifier</key><string>TEAM.com.example.app</string>"
          "<key>keychain-access-groups</key><array>";
      for (int i = 0; i < 9; ++i) {
        nine += "<string>TEAM.com.example.app.g";
        nine += static_cast<char>('1' + i);
        nine += "</string>";
      }
      nine += "</array></dict></plist>";
      AdhocSignInfo mine = {"com.example.app", "TEAM",
                            reinterpret_cast<const uint8_t*>(nine.c_str()), nine.size(), nullptr,
                            0, false, false};
      adhoc_sign_file_info(path, &mine);
      uint8_t* xml = NULL;
      uint8_t* der = NULL;
      size_t xml_len = 0, der_len = 0;
      const bool built = adhoc_update_entitlements("IDROIDAPPS", "com.example.app", path, NULL,
                                                   false, &xml, &xml_len, &der, &der_len);
      const std::string text(xml ? reinterpret_cast<const char*>(xml) : "", xml_len);
      struct AdhocPlistVal* dict = NULL;
      char groups[4096] = {0};
      adhoc_plist_parse_xml(reinterpret_cast<const uint8_t*>(text.data()), text.size(), &dict);
      const int n = dict ? adhoc_plist_value_strings(
                               adhoc_plist_dict_find(dict, "keychain-access-groups"), groups,
                               sizeof groups)
                         : 0;
      adhoc_plist_free(dict);
      const char* ninth = groups;
      for (int i = 0; i < 8 && ninth; ++i) ninth = groups + (ninth - groups) + strlen(ninth) + 1;
      check(built && n == 9 && ninth && !strcmp(ninth, "TEAM.com.example.app.g9"),
            "an update keeps all nine keychain groups, the ninth included");
      free(xml);
      free(der);
    }
  }
  {
    enum AdhocSignResult r = ADHOC_SIGN_ERROR;
    const std::string kept =
        install(path, false, kInstallerEnts, strlen(kInstallerEnts), &r);
    if (!kept.empty()) {
      const uint32_t one = 1;
      int fd = open(path, O_RDWR | O_CLOEXEC);
      if (fd >= 0) {
        const ssize_t written = pwrite(fd, &one, sizeof one, 16);
        close(fd);
        check(written == (ssize_t)sizeof one, "the load-command count can be shortened");
      }
      char group[256] = {0};
      check(adhoc_file_entitlement_strings(path, "keychain-access-groups", group, sizeof group) ==
                -1,
            "a load-command count short of its sizeofcmds is not read as declaring nothing");
      uint8_t* xml = NULL;
      uint8_t* der = NULL;
      size_t xml_len = 0, der_len = 0;
      const bool built = adhoc_update_entitlements("IDROIDAPPS", "com.example.app", path, NULL,
                                                   false, &xml, &xml_len, &der, &der_len);
      free(xml);
      free(der);
      check(!built, "and an update stops rather than sign with a group the app never had");
    }
  }
  {
    std::string many =
        "<plist version=\"1.0\"><dict>"
        "<key>application-identifier</key><string>EVILTEAM.com.example.app</string>"
        "<key>keychain-access-groups</key><array>";
    for (int i = 0; i < 40; ++i) {
      many += "<string>EVILTEAM.com.example.app.group";
      many += static_cast<char>('A' + (i % 26));
      many += static_cast<char>('a' + (i / 26));
      many += "</string>";
    }
    many += "</array></dict></plist>";
    enum AdhocSignResult r = ADHOC_SIGN_ERROR;
    const std::string kept =
        install(path, false, kInstallerEnts, strlen(kInstallerEnts), &r, many.c_str());
    if (!kept.empty()) {
      char small[64] = {0};
      check(adhoc_file_entitlement_strings(path, "keychain-access-groups", small, sizeof small) ==
                -1,
            "a group list larger than the buffer is not answered as a missing key");
      char whole[4096] = {0};
      check(adhoc_file_entitlement_strings(path, "keychain-access-groups", whole, sizeof whole) ==
                40,
            "the same list is read whole when the buffer holds it");
    }
  }
  remove(path);
  remove(payload);

  if (failures) {
    printf("%d checks failed\n", failures);
    return 1;
  }
  printf("done\n");
  return 0;
}
