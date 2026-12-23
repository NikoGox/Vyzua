// Lector XML minimo por eventos (3MF, DAE). No copia: devuelve vistas sobre el texto.
#pragma once
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace vz {

struct Xml {
    enum Kind { Start, End, Text, Eof };
    std::string_view s;
    size_t at = 0;
    std::string_view name, text;  // name sin prefijo de espacio de nombres
    std::vector<std::pair<std::string_view, std::string_view>> attrs;
    bool pendingEnd = false;

    explicit Xml(std::string_view t) : s(t) {}

    static std::string_view local(std::string_view n) {
        size_t c = n.find(':');
        return c == n.npos ? n : n.substr(c + 1);
    }
    std::string_view attr(std::string_view n) const {
        for (auto& a : attrs)
            if (a.first == n) return a.second;
        return {};
    }
    static std::string decode(std::string_view t) {
        std::string r;
        for (size_t i = 0; i < t.size(); i++) {
            if (t[i] == '&') {
                static const std::pair<std::string_view, char> ent[] = {
                    {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
                bool hit = false;
                for (auto& e : ent)
                    if (t.substr(i, e.first.size()) == e.first) {
                        r += e.second, i += e.first.size() - 1, hit = true;
                        break;
                    }
                if (hit) continue;
            }
            r += t[i];
        }
        return r;
    }
    Kind next() {
        if (pendingEnd) {
            pendingEnd = false;
            return End;
        }
        while (at < s.size()) {
            if (s[at] != '<') {
                size_t e = s.find('<', at);
                if (e == s.npos) e = s.size();
                text = s.substr(at, e - at);
                at = e;
                if (text.find_first_not_of(" \t\r\n") != text.npos) return Text;
                continue;
            }
            auto skipTo = [&](std::string_view end) {
                size_t e = s.find(end, at);
                at = e == s.npos ? s.size() : e + end.size();
            };
            if (s.substr(at, 4) == "<!--") skipTo("-->");
            else if (s.substr(at, 2) == "<?") skipTo("?>");
            else if (s.substr(at, 2) == "<!") skipTo(">");
            else return tag();
        }
        return Eof;
    }

private:
    Kind tag() {
        auto space = [](char c) { return (unsigned char)c <= ' '; };
        size_t i = at + 1, n = s.size();
        bool closing = i < n && s[i] == '/';
        if (closing) i++;
        size_t b = i;
        while (i < n && !space(s[i]) && s[i] != '>' && s[i] != '/') i++;
        name = local(s.substr(b, i - b));
        attrs.clear();
        while (i < n && s[i] != '>') {
            if (space(s[i])) {
                i++;
                continue;
            }
            if (s[i] == '/') {
                pendingEnd = !closing;
                i++;
                continue;
            }
            b = i;
            while (i < n && s[i] != '=' && s[i] != '>' && !space(s[i])) i++;
            auto key = local(s.substr(b, i - b));
            while (i < n && s[i] != '"' && s[i] != '\'' && s[i] != '>') i++;
            if (i >= n || s[i] == '>') break;
            char q = s[i++];
            b = i;
            while (i < n && s[i] != q) i++;
            attrs.emplace_back(key, s.substr(b, i - b));
            if (i < n) i++;
        }
        at = i < n ? i + 1 : n;
        return closing ? End : Start;
    }
};

}  // namespace vz
