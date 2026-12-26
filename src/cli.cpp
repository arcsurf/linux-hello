// linux-hello: command line front end.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <functional>
#include <map>

#include <pwd.h>
#include <unistd.h>

#include "common.h"
#include "pamconf.h"

#ifndef LH_VERSION
#define LH_VERSION "dev"
#endif

namespace {

bool raw = false;

std::string socketPath() {
#ifdef LH_TESTING
    if (const char *v = getenv("LH_TEST_SOCKET")) return v;
#endif
    return LH_SOCKET;
}

std::string userName(uid_t uid) {
    passwd *pw = getpwuid(uid);
    return pw ? pw->pw_name : "";
}

// The person at the keyboard, also when running through sudo or pkexec.
std::string defaultUser() {
    if (geteuid() == 0)
        for (const char *name : {"SUDO_UID", "PKEXEC_UID"})
            if (const char *v = getenv(name)) {
                std::string n = userName(uid_t(strtoul(v, nullptr, 10)));
                if (!n.empty()) return n;
            }
    return userName(getuid());
}

std::string describe(const std::string &code) {
    static const std::map<std::string, std::pair<const char *, const char *>> text = {
        {"no-face", {"no face in view", "no se ve ninguna cara"}},
        {"too-far", {"come closer to the camera", "acércate a la cámara"}},
        {"not-facing", {"look straight at the camera", "mira de frente a la cámara"}},
        {"not-live", {"the infrared light does not reach your face", "la luz infrarroja no llega a tu cara"}},
        {"multiple-faces", {"only one person may be in view", "solo puede verse a una persona"}},
        {"different-face", {"that looks like somebody else", "parece otra persona"}},
        {"not-recognized", {"face not recognised", "cara no reconocida"}},
        {"not-enrolled", {"no face enrolled for this camera yet: sudo linux-hello enroll",
                          "todavía no hay ninguna cara registrada: sudo linux-hello enroll"}},
        {"no-camera", {"no compatible infrared camera found (see: linux-hello devices)",
                       "no hay ninguna cámara infrarroja compatible (mira: linux-hello devices)"}},
        {"camera-busy", {"the camera is in use by another program", "otro programa está usando la cámara"}},
        {"camera-open", {"the camera cannot be opened", "no se puede abrir la cámara"}},
        {"camera-format", {"the camera offers no usable video format", "la cámara no ofrece un formato utilizable"}},
        {"camera-stream", {"the camera does not start", "la cámara no arranca"}},
        {"locked-out", {"too many failed attempts, use your password", "demasiados intentos fallidos, usa la contraseña"}},
        {"not-allowed", {"administrator rights are needed (use sudo)", "hacen falta permisos de administrador (usa sudo)"}},
        {"unknown-user", {"unknown user", "usuario desconocido"}},
        {"no-such-face", {"there is no face with that number", "no hay ninguna cara con ese número"}},
        {"too-many-faces", {"too many faces enrolled, remove one first", "hay demasiadas caras, elimina alguna antes"}},
        {"timeout", {"time ran out", "se acabó el tiempo"}},
        {"storage", {"the face data cannot be saved", "no se pueden guardar los datos"}},
    };
    auto it = text.find(code);
    return it == text.end() ? code : tr(it->second.first, it->second.second);
}

// Sends one request and feeds the intermediate lines to `onLine`.
int request(const std::string &req, const std::function<void(const std::string &)> &onLine, int timeoutMs = 70000) {
    int fd = LineSocket::connectTo(socketPath());
    if (fd < 0) {
        if (raw) puts("ERR no-daemon");
        else fprintf(stderr, "%s\n", tr("The linux-hello service is not running: sudo systemctl start linux-hello.socket",
                                        "El servicio linux-hello no está activo: sudo systemctl start linux-hello.socket"));
        return 3;
    }
    LineSocket s(fd);
    std::string line;
    s.send(req);
    while (s.recv(line, timeoutMs, 1 << 20)) {
        if (raw) puts(line.c_str()), fflush(stdout);
        if (line == "OK" || line.compare(0, 3, "OK ") == 0) return 0;
        if (line.compare(0, 4, "ERR ") == 0) {
            if (!raw) fprintf(stderr, "\n%s: %s\n", tr("Error", "Error"), describe(line.substr(4)).c_str());
            return 1;
        }
        if (!raw && onLine) onLine(line);
    }
    if (raw) puts("ERR timeout");
    else fprintf(stderr, "%s\n", tr("The service did not answer", "El servicio no respondió"));
    return 1;
}

int devices() {
    int n = 0;
    int r = request("DEVICES", [&](const std::string &l) {
        auto w = split(l);
        if (w.size() < 6) return;
        size_t at = 0;
        for (int i = 0; i < 5; i++) at = l.find(' ', at) + 1;
        bool ir = w[2] == "ir", hello = w[3].find("hello") != std::string::npos;
        n++;
        printf("%-13s %-9s %s  [%s]\n", w[1].c_str(), ir ? tr("infrared", "infrarroja") : tr("colour", "color"),
               l.substr(at).c_str(), w[3].c_str());
        if (hello) printf("%-13s %s\n", "", tr("Windows Hello compatible: standard face authentication control",
                                                "Compatible con Windows Hello: control estándar de autenticación facial"));
    });
    if (!r && !raw && !n) puts(tr("No cameras found", "No se encontró ninguna cámara"));
    return r;
}

int list(const std::string &user) {
    int n = 0;
    int r = request("LIST " + user, [&](const std::string &l) {
        auto w = split(l);
        if (w.size() < 4) return;
        size_t at = 0;
        for (int i = 0; i < 4 && at != std::string::npos; i++) at = l.find(' ', at + (i > 0));
        time_t t = time_t(atol(w[2].c_str()));
        char when[32] = "";
        strftime(when, sizeof when, "%Y-%m-%d %H:%M", localtime(&t));
        printf("%3s  %s  %-16s %s\n", w[1].c_str(), when, w[3].c_str(),
               at == std::string::npos ? "" : trim(l.substr(at)).c_str());
        n++;
    });
    if (!r && !raw && !n) puts(tr("No faces enrolled", "No hay caras registradas"));
    return r;
}

int enroll(const std::string &user, const std::string &label, bool preview) {
    if (!raw) printf(tr("Enrolling the face of %s. Look at the camera and move your head slowly.\n",
                        "Registrando la cara de %s. Mira a la cámara y mueve la cabeza despacio.\n"), user.c_str());
    int r = request("ENROLL " + user + (preview ? " 1 " : " 0 ") + label, [](const std::string &l) {
        auto w = split(l);
        if (w[0] == "PROGRESS" && w.size() == 3) {
            int done = atoi(w[1].c_str()), total = atoi(w[2].c_str());
            printf("\r\033[K[%s%s] %d/%d", std::string(size_t(done), '#').c_str(),
                   std::string(size_t(total - done), '.').c_str(), done, total);
        } else if (w[0] == "INFO" && w.size() > 1) {
            printf("\r\033[K%s", describe(w[1]).c_str());
        }
        fflush(stdout);
    });
    if (!r && !raw)
        printf("\n%s\n", tr("Face enrolled. Turn it on with: sudo linux-hello enable",
                            "Cara registrada. Actívala con: sudo linux-hello enable"));
    return r;
}

int test(const std::string &user) {
    int good = 0, total = 0;
    int r = request("TEST " + user, [&](const std::string &l) {
        auto w = split(l);
        if (w[0] == "SCORE" && w.size() == 3) {
            bool ok = atof(w[1].c_str()) >= atof(w[2].c_str());
            total++, good += ok;
            printf("\r\033[K%s  %s (%s %s)", ok ? "✔" : "✘", w[1].c_str(), tr("needs", "mínimo"), w[2].c_str());
        } else if (w.size() > 1) {
            printf("\r\033[K%s", describe(w[1]).c_str());
        }
        fflush(stdout);
    });
    if (!r && !raw) printf("\n%d/%d %s\n", good, total, tr("frames recognised", "imágenes reconocidas"));
    return r;
}

int configure(bool enable, std::vector<std::string> targets) {
    if (geteuid() != 0) {
        fprintf(stderr, "%s\n", describe("not-allowed").c_str());
        return 2;
    }
    PamPaths paths;
    int rc = 0;
    std::vector<std::string> services;
    if (targets.empty() && enable) targets = {"sudo", "polkit", "lock"};
    if (!enable && (targets.empty() || (targets.size() == 1 && targets[0] == "all"))) {
        services = pamEnabledServices(paths);
    } else {
        for (auto &t : targets) {
            std::string error;
            auto found = pamServices(t, paths, error);
            if (!error.empty()) fprintf(stderr, "%s\n", error.c_str()), rc = 1;
            else if (found.empty()) printf("%s: %s\n", t.c_str(), tr("nothing to configure here", "aquí no hay nada que configurar"));
            services.insert(services.end(), found.begin(), found.end());
        }
    }
    for (auto &s : services) {
        std::string error;
        if (enable ? pamEnable(s, paths, error) : pamDisable(s, paths, error))
            printf("%s %s\n", enable ? tr("enabled: ", "activado:   ") : tr("disabled:", "desactivado:"), s.c_str());
        else fprintf(stderr, "%s\n", error.c_str()), rc = 1;
    }
    return rc;
}

// For the GUI: which groups exist on this system and which are on.
int targets() {
    PamPaths paths;
    for (const char *t : {"sudo", "polkit", "lock", "login"}) {
        std::string error;
        auto services = pamServices(t, paths, error);
        size_t on = 0;
        for (auto &s : services) on += pamEnabled(s, paths);
        printf("TARGET %s %s\n", t, services.empty() ? "none" : on == services.size() ? "on" : "off");
    }
    return 0;
}

int status(const std::string &user) {
    printf("linux-hello %s\n\n%s\n", LH_VERSION, tr("Cameras", "Cámaras"));
    int r = devices();
    printf("\n%s %s\n", tr("Faces of", "Caras de"), user.c_str());
    if (!r) r = list(user);
    printf("\n%s\n", tr("Enabled for", "Activado para"));
    auto on = pamEnabledServices({});
    if (on.empty()) puts(tr("nothing yet: sudo linux-hello enable", "nada todavía: sudo linux-hello enable"));
    for (auto &s : on) printf("  %s\n", s.c_str());
    return r;
}

void usage() {
    puts(tr(
        "linux-hello: sign in with your face using a Windows Hello infrared camera\n\n"
        "  linux-hello status                     cameras, faces and enabled services\n"
        "  linux-hello devices                    list cameras\n"
        "  sudo linux-hello enroll [--label TXT]  register your face\n"
        "  linux-hello list                       list registered faces\n"
        "  sudo linux-hello remove ID|all         delete registered faces\n"
        "  sudo linux-hello test                  show live recognition scores\n"
        "  sudo linux-hello enable [TARGET...]    use the face for: sudo polkit lock login\n"
        "  sudo linux-hello disable [TARGET...]   stop using it (default: everywhere)\n"
        "  linux-hello verify                     run one recognition, exit code 0 if it is you\n\n"
        "Options: --user NAME, --version, --help\n"
        "Without targets, enable covers sudo, polkit and lock. TARGET may also be a PAM service name.",
        "linux-hello: inicia sesión con tu cara usando una cámara infrarroja Windows Hello\n\n"
        "  linux-hello status                     cámaras, caras y servicios activados\n"
        "  linux-hello devices                    lista las cámaras\n"
        "  sudo linux-hello enroll [--label TXT]  registra tu cara\n"
        "  linux-hello list                       lista las caras registradas\n"
        "  sudo linux-hello remove ID|all         borra caras registradas\n"
        "  sudo linux-hello test                  muestra la puntuación en directo\n"
        "  sudo linux-hello enable [DESTINO...]   usa la cara en: sudo polkit lock login\n"
        "  sudo linux-hello disable [DESTINO...]  deja de usarla (por defecto, en todo)\n"
        "  linux-hello verify                     un reconocimiento; código 0 si eres tú\n\n"
        "Opciones: --user NOMBRE, --version, --help\n"
        "Sin destinos, enable cubre sudo, polkit y lock. DESTINO también puede ser un servicio PAM."));
}

}  // namespace

int main(int argc, char **argv) {
    std::string user, label;
    bool preview = false;
    std::vector<std::string> args;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if ((a == "--user" || a == "-u") && i + 1 < argc) user = argv[++i];
        else if (a == "--label" && i + 1 < argc) label = argv[++i];
        else if (a == "--raw") raw = true;          // machine readable, used by the GUI
        else if (a == "--preview") preview = true;  // adds FRAME lines to --raw enroll
        else if (a == "--version") return printf("linux-hello %s\n", LH_VERSION), 0;
        else if (a == "--help" || a == "-h") return usage(), 0;
        else if (a.size() > 1 && a[0] == '-') return usage(), 2;
        else args.push_back(a);
    }
    if (args.empty()) return usage(), 2;
    if (user.empty()) user = defaultUser();
    if (!validUserName(user)) return fprintf(stderr, "%s\n", describe("unknown-user").c_str()), 2;
    for (char &c : label)
        if ((unsigned char)c < 32) c = ' ';
    const std::string cmd = args[0];
    args.erase(args.begin());
    if (cmd == "enable" || cmd == "disable") return configure(cmd == "enable", args);
    if (cmd == "remove" && args.size() == 1 && split(args[0]).size() == 1) return request("REMOVE " + user + " " + args[0], nullptr);
    if (!args.empty()) return usage(), 2;
    if (cmd == "status") return status(user);
    if (cmd == "targets") return targets();
    if (cmd == "devices") return devices();
    if (cmd == "list") return list(user);
    if (cmd == "enroll") return enroll(user, label, preview);
    if (cmd == "test") return test(user);
    if (cmd == "verify") {
        int r = request("AUTH " + user, nullptr);
        if (!r && !raw) puts(tr("It is you", "Eres tú"));
        return r;
    }
    return usage(), 2;
}
