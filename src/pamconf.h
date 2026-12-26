// Adds and removes the pam_linux_hello rule in individual PAM services.
#pragma once
#include <string>
#include <vector>

struct PamPaths {
    std::string etc = "/etc/pam.d";
    std::vector<std::string> vendor = {"/usr/lib/pam.d", "/usr/etc/pam.d", "/usr/share/pam.d"};
};

// Pure text transformations, exposed for the tests.
std::string pamInsert(const std::string &content, bool &ok);
std::string pamStrip(const std::string &content);

// Expands sudo|polkit|lock|login|all, or a literal service name, into the
// services installed here. Sets `error` for services that must not be touched.
std::vector<std::string> pamServices(const std::string &target, const PamPaths &p, std::string &error);

bool pamEnabled(const std::string &service, const PamPaths &p);
bool pamEnable(const std::string &service, const PamPaths &p, std::string &error);
bool pamDisable(const std::string &service, const PamPaths &p, std::string &error);
std::vector<std::string> pamEnabledServices(const PamPaths &p);
