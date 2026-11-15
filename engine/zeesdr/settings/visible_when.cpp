// SPDX-License-Identifier: GPL-3.0-or-later
#include <zeesdr/settings/visible_when.h>

#include <algorithm>
#include <cctype>
#include <charconv>

namespace zeesdr {

using nlohmann::json;

struct VisibleWhen::Node {
    enum class Kind { Or, And, Not, Ident, Literal, Cmp, Group } kind{};
    std::shared_ptr<const Node> a, b;               // Not/Group: a; Cmp: a=identifier, b=literal
    std::vector<std::shared_ptr<const Node>> kids;  // Or/And: flat n-ary operands (keeps trees shallow)
    std::string ident;                              // Ident
    json literal;                                   // Literal
    bool negate = false;                            // Cmp: true for '!='
};

namespace {
using Node = VisibleWhen::Node;
using NodeP = std::shared_ptr<const Node>;

bool truthy(const json& v) {
    if (v.is_boolean()) return v.get<bool>();
    if (v.is_number()) return v.get<double>() != 0.0;
    if (v.is_string()) return !v.get<std::string>().empty();
    return false;
}

bool jsonEquals(const json& l, const json& r) {
    if (l.is_number_integer() && r.is_number_integer()) return l == r;  // exact integer comparison
    if (l.is_number() && r.is_number()) return l.get<double>() == r.get<double>();
    if (l.type() != r.type()) return false;
    return l == r;
}

// Evaluates to a json value; nullopt means unknown identifier.
std::optional<json> eval(const Node& n, const VisibleWhenContext& ctx) {
    switch (n.kind) {
    case Node::Kind::Or:
        for (const auto& k : n.kids) {
            auto v = eval(*k, ctx);
            if (v && truthy(*v)) return json(true);
        }
        return json(false);
    case Node::Kind::And:
        for (const auto& k : n.kids) {
            auto v = eval(*k, ctx);
            if (!v || !truthy(*v)) return json(false);
        }
        return json(true);
    case Node::Kind::Not: {
        auto v = eval(*n.a, ctx);
        return json(!(v && truthy(*v)));
    }
    case Node::Kind::Group: {
        auto v = eval(*n.a, ctx);
        return json(v && truthy(*v));
    }
    case Node::Kind::Ident:
        return ctx.lookup ? ctx.lookup(n.ident) : std::nullopt;
    case Node::Kind::Literal:
        return n.literal;
    case Node::Kind::Cmp: {
        auto v = eval(*n.a, ctx);
        if (!v) return json(false);  // unknown identifier -> false
        bool eq = jsonEquals(*v, n.b->literal);
        return json(n.negate ? !eq : eq);
    }
    }
    return std::nullopt;
}

struct ParseError {
    std::string msg;
};

class Parser {
public:
    static constexpr size_t kMaxLength = 4096;
    static constexpr int kMaxDepth = 64;

    explicit Parser(std::string_view s) : s_(s) {}

    NodeP parseAll() {
        if (s_.size() > kMaxLength) fail("expression too long", 0);
        skipWs();
        if (pos_ >= s_.size()) return nullptr;
        auto n = parseOr();
        skipWs();
        if (pos_ < s_.size()) fail("unexpected '" + std::string(1, s_[pos_]) + "'");
        return n;
    }
    std::vector<std::string> idents;

private:
    std::string_view s_;
    size_t pos_ = 0;
    int depth_ = 0;

    struct DepthGuard {
        Parser& p;
        explicit DepthGuard(Parser& pp) : p(pp) {
            if (++p.depth_ > kMaxDepth) p.fail("expression too deeply nested");
        }
        ~DepthGuard() { --p.depth_; }
    };

    [[noreturn]] void fail(const std::string& m) { fail(m, pos_); }
    [[noreturn]] void fail(const std::string& m, size_t at) {
        throw ParseError{"col " + std::to_string(at + 1) + ": " + m};
    }
    void skipWs() {
        while (pos_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[pos_]))) pos_++;
    }
    bool eat(std::string_view tok) {
        skipWs();
        if (s_.substr(pos_, tok.size()) == tok) {
            pos_ += tok.size();
            return true;
        }
        return false;
    }
    static std::shared_ptr<Node> mk(Node::Kind k, NodeP a = nullptr, NodeP b = nullptr) {
        auto n = std::make_shared<Node>();
        n->kind = k;
        n->a = std::move(a);
        n->b = std::move(b);
        return n;
    }

    NodeP parseOr() {
        NodeP first = parseAnd();
        if (!eat("||")) return first;
        auto n = mk(Node::Kind::Or);
        n->kids.push_back(first);
        do n->kids.push_back(parseAnd());
        while (eat("||"));
        return n;
    }
    NodeP parseAnd() {
        NodeP first = parseUnary();
        if (!eat("&&")) return first;
        auto n = mk(Node::Kind::And);
        n->kids.push_back(first);
        do n->kids.push_back(parseUnary());
        while (eat("&&"));
        return n;
    }
    NodeP parseUnary() {
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == '!') {
            DepthGuard g(*this);
            pos_++;
            return mk(Node::Kind::Not, parseUnary());
        }
        return parseCmp();
    }
    NodeP parseCmp() {
        NodeP atom = parseAtom();
        skipWs();
        // Design choice: only a plain identifier may be compared; "(x) == 1" is rejected.
        if (atom->kind == Node::Kind::Group && (s_.substr(pos_, 2) == "==" || s_.substr(pos_, 2) == "!="))
            fail("left side of a comparison must be an identifier");
        bool neg = false;
        if (eat("==")) neg = false;
        else if (eat("!=")) neg = true;
        else return atom;
        auto n = mk(Node::Kind::Cmp, atom, parseLiteral());
        n->negate = neg;
        return n;
    }
    static bool identStart(char c) { return c == '@' || c == '_' || std::isalpha(static_cast<unsigned char>(c)); }
    static bool identCont(char c) { return c == '_' || c == '.' || std::isalnum(static_cast<unsigned char>(c)); }

    NodeP parseAtom() {
        skipWs();
        if (pos_ >= s_.size()) fail("expected identifier or '('");
        if (s_[pos_] == '(') {
            DepthGuard g(*this);
            pos_++;
            NodeP inner = parseOr();
            if (!eat(")")) fail("expected ')'");
            return mk(Node::Kind::Group, inner);
        }
        if (!identStart(s_[pos_])) fail("expected identifier or '(' but found '" + std::string(1, s_[pos_]) + "'");
        size_t start = pos_++;
        while (pos_ < s_.size() && identCont(s_[pos_])) pos_++;
        auto n = mk(Node::Kind::Ident);
        n->ident = std::string(s_.substr(start, pos_ - start));
        if (std::find(idents.begin(), idents.end(), n->ident) == idents.end()) idents.push_back(n->ident);
        return n;
    }
    NodeP parseLiteral() {
        skipWs();
        if (pos_ >= s_.size()) fail("expected literal");
        auto lit = mk(Node::Kind::Literal);
        char c = s_[pos_];
        if (c == '\'') {
            size_t open = pos_++;
            std::string out;
            while (true) {
                if (pos_ >= s_.size()) {
                    pos_ = open;
                    fail("unterminated string literal");
                }
                char ch = s_[pos_++];
                if (ch == '\'') break;
                if (ch == '\\' && pos_ < s_.size() && (s_[pos_] == '\'' || s_[pos_] == '\\')) ch = s_[pos_++];
                out.push_back(ch);
            }
            lit->literal = out;
        } else if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            size_t start = pos_;
            if (c == '-') pos_++;
            size_t digits = 0;
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) pos_++, digits++;
            if (!digits) fail("expected digits");
            bool frac = false;
            if (pos_ < s_.size() && s_[pos_] == '.') {
                frac = true;
                pos_++;
                size_t fd = 0;
                while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) pos_++, fd++;
                if (!fd) fail("expected digits after '.'");
            }
            const char* b = s_.data() + start;
            const char* e = s_.data() + pos_;
            if (!frac) {
                long long iv = 0;
                auto r = std::from_chars(b, e, iv);
                if (r.ec != std::errc() || r.ptr != e) fail("number out of range", start);
                lit->literal = iv;
            } else {
                double dv = 0;
                auto r = std::from_chars(b, e, dv);
                if (r.ec != std::errc() || r.ptr != e) fail("number out of range", start);
                lit->literal = dv;
            }
        } else if (s_.substr(pos_, 4) == "true" && (pos_ + 4 >= s_.size() || !identCont(s_[pos_ + 4]))) {
            pos_ += 4;
            lit->literal = true;
        } else if (s_.substr(pos_, 5) == "false" && (pos_ + 5 >= s_.size() || !identCont(s_[pos_ + 5]))) {
            pos_ += 5;
            lit->literal = false;
        } else {
            fail("expected literal (string, number, true or false)");
        }
        return lit;
    }
};
}  // namespace

std::variant<VisibleWhen, std::string> VisibleWhen::parse(std::string_view expr) {
    Parser p(expr);
    try {
        VisibleWhen vw;
        vw.root_ = p.parseAll();
        vw.idents_ = std::move(p.idents);
        return vw;
    } catch (const ParseError& e) {
        return e.msg;
    }
}

bool VisibleWhen::evaluate(const VisibleWhenContext& ctx) const {
    if (!root_) return true;
    auto v = eval(*root_, ctx);
    return v && truthy(*v);
}

}  // namespace zeesdr
