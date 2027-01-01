#include "daqn.hpp"

std::vector<SourceFile> g_files;
std::vector<std::string> g_include_dirs;

[[noreturn]] void fail(SourceLoc loc, const std::string& msg) {
    throw CompileError{loc, msg};
}

std::string format_error(const CompileError& e) {
    std::string out;
    if (e.loc.file >= 0 && e.loc.file < (int)g_files.size()) {
        out += g_files[e.loc.file].path;
        out += ":";
        out += std::to_string(e.loc.line);
        out += ":";
        out += std::to_string(e.loc.col);
        out += ": error: ";
    } else {
        out += "error: ";
    }
    out += e.msg;
    return out;
}

Lexer::Lexer(int file_index, const std::string& src) : file_index(file_index), src(src) {}

char Lexer::peek(size_t off) const {
    if (pos + off >= src.size()) return '\0';
    return src[pos + off];
}

char Lexer::advance() {
    if (pos >= src.size()) return '\0';
    char c = src[pos++];
    if (c == '\n') {
        line++;
        col = 1;
    } else {
        col++;
    }
    return c;
}

void Lexer::skip_ws() {
    for (;;) {
        char c = peek();
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            advance();
            continue;
        }
        if (c == '/' && peek(1) == '/') {
            while (pos < src.size() && peek() != '\n') advance();
            continue;
        }
        if (c == '/' && peek(1) == '*') {
            SourceLoc loc{file_index, line, col};
            advance();
            advance();
            int depth = 1;
            while (depth > 0) {
                if (pos >= src.size()) fail(loc, "unterminated block comment");
                if (peek() == '/' && peek(1) == '*') {
                    advance();
                    advance();
                    depth++;
                } else if (peek() == '*' && peek(1) == '/') {
                    advance();
                    advance();
                    depth--;
                } else {
                    advance();
                }
            }
            continue;
        }
        break;
    }
}

Token Lexer::lex_float(SourceLoc loc) {
    Token t;
    t.kind = TokKind::FloatLit;
    t.loc = loc;
    std::string text;
    while ((peek() >= '0' && peek() <= '9') || peek() == '_') {
        char c = advance();
        if (c != '_') text.push_back(c);
    }
    if (peek() == '.') {
        text.push_back(advance());
        while ((peek() >= '0' && peek() <= '9') || peek() == '_') {
            char c = advance();
            if (c != '_') text.push_back(c);
        }
    }
    if (peek() == 'e' || peek() == 'E') {
        text.push_back(advance());
        if (peek() == '+' || peek() == '-') text.push_back(advance());
        bool any = false;
        while ((peek() >= '0' && peek() <= '9') || peek() == '_') {
            char c = advance();
            if (c != '_') {
                text.push_back(c);
                any = true;
            }
        }
        if (!any) fail(loc, "invalid floating-point literal exponent");
    }
    char* end = nullptr;
    double v = std::strtod(text.c_str(), &end);
    if (!end || *end != '\0') fail(loc, "invalid floating-point literal");
    t.fval = v;
    t.text = text;
    return t;
}

Token Lexer::lex_number(SourceLoc loc) {
    Token t;
    t.kind = TokKind::IntLit;
    t.loc = loc;
    {
        size_t p = pos;
        while (p < src.size() && ((src[p] >= '0' && src[p] <= '9') || src[p] == '_')) p++;
        bool is_float = false;
        if (p < src.size() && src[p] == '.' && p + 1 < src.size() && src[p + 1] >= '0' && src[p + 1] <= '9') is_float = true;
        if (p < src.size() && (src[p] == 'e' || src[p] == 'E')) {
            size_t q = p + 1;
            if (q < src.size() && (src[q] == '+' || src[q] == '-')) q++;
            if (q < src.size() && src[q] >= '0' && src[q] <= '9') is_float = true;
        }
        if (is_float) return lex_float(loc);
    }
    uint64_t base = 10;
    if (peek() == '0' && (peek(1) == 'x' || peek(1) == 'X')) {
        base = 16;
        advance();
        advance();
    } else if (peek() == '0' && (peek(1) == 'b' || peek(1) == 'B')) {
        base = 2;
        advance();
        advance();
    } else if (peek() == '0' && (peek(1) == 'o' || peek(1) == 'O')) {
        base = 8;
        advance();
        advance();
    }
    uint64_t value = 0;
    bool any = false;
    bool last_us = false;
    for (;;) {
        char c = peek();
        if (c == '_') {
            any = true;
            last_us = true;
            advance();
            continue;
        }
        int digit = -1;
        if (c >= '0' && c <= '9') digit = c - '0';
        else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
        if (digit < 0 || (uint64_t)digit >= base) break;
        if (value > (UINT64_MAX - (uint64_t)digit) / base) {
            fail(loc, "integer literal is too large for 64 bits");
        }
        value = value * base + (uint64_t)digit;
        any = true;
        last_us = false;
        advance();
    }
    if (!any || last_us) fail(loc, "invalid integer literal");
    if ((peek() >= 'a' && peek() <= 'z') || (peek() >= 'A' && peek() <= 'Z') || peek() == '_') {
        fail(loc, "invalid suffix on integer literal");
    }
    t.uval = value;
    return t;
}

Token Lexer::lex_ident(SourceLoc loc) {
    Token t;
    t.kind = TokKind::Ident;
    t.loc = loc;
    while ((peek() >= 'a' && peek() <= 'z') || (peek() >= 'A' && peek() <= 'Z') ||
           (peek() >= '0' && peek() <= '9') || peek() == '_') {
        t.text.push_back(advance());
    }
    return t;
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

Token Lexer::lex_string(SourceLoc loc) {
    Token t;
    t.kind = TokKind::StrLit;
    t.loc = loc;
    advance();
    while (true) {
        if (pos >= src.size() || peek() == '\n') fail(loc, "unterminated string literal");
        char c = advance();
        if (c == '"') break;
        if (c != '\\') {
            t.text.push_back(c);
            continue;
        }
        if (pos >= src.size()) fail(loc, "unterminated escape sequence");
        char e = advance();
        switch (e) {
            case 'n': t.text.push_back('\n'); break;
            case 't': t.text.push_back('\t'); break;
            case 'r': t.text.push_back('\r'); break;
            case '0': t.text.push_back('\0'); break;
            case '\\': t.text.push_back('\\'); break;
            case '"': t.text.push_back('"'); break;
            case '\'': t.text.push_back('\''); break;
            case 'x': {
                int h1 = hex_digit(peek());
                if (h1 < 0) fail(loc, "invalid hex escape sequence");
                advance();
                int h2 = hex_digit(peek());
                if (h2 < 0) fail(loc, "invalid hex escape sequence");
                advance();
                t.text.push_back((char)(h1 * 16 + h2));
                break;
            }
            default:
                fail(loc, std::string("unknown escape sequence '\\") + e + "'");
        }
    }
    return t;
}

Token Lexer::lex_char(SourceLoc loc) {
    Token t;
    t.kind = TokKind::CharLit;
    t.loc = loc;
    advance();
    if (pos >= src.size() || peek() == '\n') fail(loc, "unterminated character literal");
    uint64_t value = 0;
    char c = advance();
    if (c == '\\') {
        if (pos >= src.size()) fail(loc, "unterminated character literal");
        char e = advance();
        switch (e) {
            case 'n': value = '\n'; break;
            case 't': value = '\t'; break;
            case 'r': value = '\r'; break;
            case '0': value = 0; break;
            case '\\': value = '\\'; break;
            case '"': value = '"'; break;
            case '\'': value = '\''; break;
            case 'x': {
                int h1 = hex_digit(peek());
                if (h1 < 0) fail(loc, "invalid hex escape sequence");
                advance();
                int h2 = hex_digit(peek());
                if (h2 < 0) fail(loc, "invalid hex escape sequence");
                advance();
                value = (uint64_t)(h1 * 16 + h2);
                break;
            }
            default:
                fail(loc, std::string("unknown escape sequence '\\") + e + "'");
        }
    } else {
        value = (unsigned char)c;
    }
    if (peek() != '\'') fail(loc, "character literal must contain exactly one character");
    advance();
    t.uval = value;
    return t;
}

std::vector<Token> Lexer::run() {
    std::vector<Token> out;
    for (;;) {
        skip_ws();
        SourceLoc loc{file_index, line, col};
        char c = peek();
        if (c == '\0' && pos >= src.size()) {
            Token t;
            t.kind = TokKind::End;
            t.loc = loc;
            out.push_back(t);
            break;
        }
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_') {
            out.push_back(lex_ident(loc));
            continue;
        }
        if (c >= '0' && c <= '9') {
            out.push_back(lex_number(loc));
            continue;
        }
        if (c == '"') {
            out.push_back(lex_string(loc));
            continue;
        }
        if (c == '\'') {
            out.push_back(lex_char(loc));
            continue;
        }
        auto simple = [&](TokKind k, int n) {
            Token t;
            t.kind = k;
            t.loc = loc;
            for (int i = 0; i < n; i++) advance();
            out.push_back(t);
        };
        switch (c) {
            case '(': simple(TokKind::LParen, 1); continue;
            case ')': simple(TokKind::RParen, 1); continue;
            case '{': simple(TokKind::LBrace, 1); continue;
            case '}': simple(TokKind::RBrace, 1); continue;
            case '[': simple(TokKind::LBracket, 1); continue;
            case ']': simple(TokKind::RBracket, 1); continue;
            case ',': simple(TokKind::Comma, 1); continue;
            case ';': simple(TokKind::Semi, 1); continue;
            case ':': simple(TokKind::Colon, 1); continue;
            case '~': simple(TokKind::Tilde, 1); continue;
            case '.':
                if (peek(1) == '.') simple(TokKind::DotDot, 2);
                else simple(TokKind::Dot, 1);
                continue;
            case '+':
                if (peek(1) == '=') simple(TokKind::PlusEq, 2);
                else simple(TokKind::Plus, 1);
                continue;
            case '-':
                if (peek(1) == '=') simple(TokKind::MinusEq, 2);
                else if (peek(1) == '>') simple(TokKind::Arrow, 2);
                else simple(TokKind::Minus, 1);
                continue;
            case '*':
                if (peek(1) == '=') simple(TokKind::StarEq, 2);
                else simple(TokKind::Star, 1);
                continue;
            case '/':
                if (peek(1) == '=') simple(TokKind::SlashEq, 2);
                else simple(TokKind::Slash, 1);
                continue;
            case '%':
                if (peek(1) == '=') simple(TokKind::PercentEq, 2);
                else simple(TokKind::Percent, 1);
                continue;
            case '^':
                if (peek(1) == '=') simple(TokKind::CaretEq, 2);
                else simple(TokKind::Caret, 1);
                continue;
            case '!':
                if (peek(1) == '=') simple(TokKind::Ne, 2);
                else simple(TokKind::Bang, 1);
                continue;
            case '=':
                if (peek(1) == '=') simple(TokKind::EqEq, 2);
                else if (peek(1) == '>') simple(TokKind::FatArrow, 2);
                else simple(TokKind::Eq, 1);
                continue;
            case '<':
                if (peek(1) == '<' && peek(2) == '=') simple(TokKind::ShlEq, 3);
                else if (peek(1) == '<') simple(TokKind::Shl, 2);
                else if (peek(1) == '=') simple(TokKind::Le, 2);
                else simple(TokKind::Lt, 1);
                continue;
            case '>':
                if (peek(1) == '>' && peek(2) == '=') simple(TokKind::ShrEq, 3);
                else if (peek(1) == '>') simple(TokKind::Shr, 2);
                else if (peek(1) == '=') simple(TokKind::Ge, 2);
                else simple(TokKind::Gt, 1);
                continue;
            case '&':
                if (peek(1) == '&') simple(TokKind::AndAnd, 2);
                else if (peek(1) == '=') simple(TokKind::AmpEq, 2);
                else simple(TokKind::Amp, 1);
                continue;
            case '|':
                if (peek(1) == '|') simple(TokKind::OrOr, 2);
                else if (peek(1) == '=') simple(TokKind::PipeEq, 2);
                else simple(TokKind::Pipe, 1);
                continue;
            default:
                fail(loc, std::string("unexpected character '") + c + "'");
        }
    }
    return out;
}
