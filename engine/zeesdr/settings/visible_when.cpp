// SPDX-License-Identifier: GPL-3.0-or-later
#include <zeesdr/settings/visible_when.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace zeesdr {

using nlohmann::json;

struct VisibleWhen::Node {
    enum class Kind { Or, And, Not, Ident, Literal, Cmp, Group } kind{};
    std::shared_ptr<const Node> a, b;  // children (Or/And: a,b; Not/Group: a; Cmp: a=operand, b=literal)
    std::string ident;                 // Ident
    json literal;                      // Literal
    bool negate = false;               // Cmp: true for '!='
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
    if (l.is_number() && r.is_number()) return l.get<double>() == r.get<double>();
    if (l.type() != r.type()) return false;
    return l == r;
}

// Evaluates to a json value; nullopt means unknown identifier.
std::optional<json> eval(const Node& n, const VisibleWhenContext& ctx) {
    switch (n.kind) {
    case Node::Kind::Or: {
        auto l = eval(*n.a, ctx);
        if (l && truthy(*l)) return json(true);
        auto r = eval(*n.b, ctx);
        return json(r && truthy(*r));
    }
    case Node::Kind::And: {
        auto l = eval(*n.a, ctx);
        if (!l || !truthy(*l)) return json(false);
        auto r = eval(*n.b, ctx);
        return json(r && truthy(*r));
    }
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
    explicit Parser(std::string_view s) : s_(s) {}

    NodeP parseAll() {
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

    [[noreturn]] void fail(const std::string& m) { throw ParseError{"col " + std::to_string(pos_ + 1) + ": " + m}; }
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
        NodeP l = parseAnd();
        while (eat("||")) l = mk(Node::Kind::Or, l, parseAnd());
        return l;
    }
    NodeP parseAnd() {
        NodeP l = parseUnary();
        while (eat("&&")) l = mk(Node::Kind::And, l, parseUnary());
        return l;
    }
    NodeP parseUnary() {
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == '!') {
            pos_++;
            return mk(Node::Kind::Not, parseUnary());
        }
        return parseCmp();
    }
    NodeP parseCmp() {
        NodeP atom = parseAtom();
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
            if (pos_ < s_.size() && s_[pos_] == '.') {
                pos_++;
                size_t frac = 0;
                while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) pos_++, frac++;
                if (!frac) fail("expected digits after '.'");
            }
            lit->literal = std::strtod(std::string(s_.substr(start, pos_ - start)).c_str(), nullptr);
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
