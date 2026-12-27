#pragma once
// Minimal JSON reader (no external dependencies). Only what OInflation needs.
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace OInf::Json
{
	struct Value
	{
		enum class Type { Null, Bool, Number, String, Array, Object };

		Type                          type{ Type::Null };
		bool                          b{ false };
		double                        n{ 0.0 };
		std::string                   s;
		std::vector<Value>            a;
		std::map<std::string, Value>  o;

		bool IsObject() const { return type == Type::Object; }
		bool IsArray() const { return type == Type::Array; }
		bool IsString() const { return type == Type::String; }
		bool IsNumber() const { return type == Type::Number; }

		const Value* Find(const std::string& key) const
		{
			if (type != Type::Object) return nullptr;
			auto it = o.find(key);
			return it == o.end() ? nullptr : &it->second;
		}
	};

	class Parser
	{
	public:
		explicit Parser(const std::string& text) : _t(text) {}

		bool Parse(Value& out)
		{
			SkipWs();
			if (!ParseValue(out, 0)) return false;
			return true;
		}

	private:
		const std::string& _t;
		size_t             _p{ 0 };

		void SkipWs()
		{
			while (_p < _t.size()) {
				char c = _t[_p];
				if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
					++_p;
				} else if (c == '/' && _p + 1 < _t.size() && _t[_p + 1] == '/') {
					while (_p < _t.size() && _t[_p] != '\n') ++_p;
				} else if (c == '/' && _p + 1 < _t.size() && _t[_p + 1] == '*') {
					_p += 2;
					while (_p + 1 < _t.size() && !(_t[_p] == '*' && _t[_p + 1] == '/')) ++_p;
					_p += 2;
				} else {
					break;
				}
			}
			// UTF-8 BOM at the very start
			if (_p == 0 && _t.size() >= 3 && (unsigned char)_t[0] == 0xEF && (unsigned char)_t[1] == 0xBB && (unsigned char)_t[2] == 0xBF) {
				_p = 3;
				SkipWs();
			}
		}

		bool ParseValue(Value& v, int depth)
		{
			if (depth > 64 || _p >= _t.size()) return false;
			char c = _t[_p];
			if (c == '{') return ParseObject(v, depth);
			if (c == '[') return ParseArray(v, depth);
			if (c == '"') {
				v.type = Value::Type::String;
				return ParseString(v.s);
			}
			if (c == 't' && _t.compare(_p, 4, "true") == 0) { _p += 4; v.type = Value::Type::Bool; v.b = true; return true; }
			if (c == 'f' && _t.compare(_p, 5, "false") == 0) { _p += 5; v.type = Value::Type::Bool; v.b = false; return true; }
			if (c == 'n' && _t.compare(_p, 4, "null") == 0) { _p += 4; v.type = Value::Type::Null; return true; }
			return ParseNumber(v);
		}

		bool ParseNumber(Value& v)
		{
			size_t start = _p;
			while (_p < _t.size()) {
				char c = _t[_p];
				if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E') ++_p;
				else break;
			}
			if (start == _p) return false;
			try {
				v.n = std::stod(_t.substr(start, _p - start));
			} catch (...) {
				return false;
			}
			v.type = Value::Type::Number;
			return true;
		}

		static void AppendUtf8(std::string& out, unsigned cp)
		{
			if (cp < 0x80) out += (char)cp;
			else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
			else { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
		}

		bool ParseString(std::string& out)
		{
			if (_t[_p] != '"') return false;
			++_p;
			out.clear();
			while (_p < _t.size()) {
				char c = _t[_p++];
				if (c == '"') return true;
				if (c == '\\') {
					if (_p >= _t.size()) return false;
					char e = _t[_p++];
					switch (e) {
					case 'n': out += '\n'; break;
					case 't': out += '\t'; break;
					case 'r': out += '\r'; break;
					case 'b': out += '\b'; break;
					case 'f': out += '\f'; break;
					case 'u': {
						if (_p + 4 > _t.size()) return false;
						unsigned cp = 0;
						try { cp = (unsigned)std::stoul(_t.substr(_p, 4), nullptr, 16); } catch (...) { return false; }
						_p += 4;
						AppendUtf8(out, cp);
						break;
					}
					default: out += e; break;
					}
				} else {
					out += c;
				}
			}
			return false;
		}

		bool ParseArray(Value& v, int depth)
		{
			v.type = Value::Type::Array;
			++_p;
			SkipWs();
			if (_p < _t.size() && _t[_p] == ']') { ++_p; return true; }
			while (_p < _t.size()) {
				Value item;
				SkipWs();
				if (!ParseValue(item, depth + 1)) return false;
				v.a.push_back(std::move(item));
				SkipWs();
				if (_p >= _t.size()) return false;
				if (_t[_p] == ',') { ++_p; SkipWs(); if (_p < _t.size() && _t[_p] == ']') { ++_p; return true; } continue; }
				if (_t[_p] == ']') { ++_p; return true; }
				return false;
			}
			return false;
		}

		bool ParseObject(Value& v, int depth)
		{
			v.type = Value::Type::Object;
			++_p;
			SkipWs();
			if (_p < _t.size() && _t[_p] == '}') { ++_p; return true; }
			while (_p < _t.size()) {
				SkipWs();
				std::string key;
				if (_p >= _t.size() || _t[_p] != '"' || !ParseString(key)) return false;
				SkipWs();
				if (_p >= _t.size() || _t[_p] != ':') return false;
				++_p;
				SkipWs();
				Value item;
				if (!ParseValue(item, depth + 1)) return false;
				v.o[key] = std::move(item);
				SkipWs();
				if (_p >= _t.size()) return false;
				if (_t[_p] == ',') { ++_p; SkipWs(); if (_p < _t.size() && _t[_p] == '}') { ++_p; return true; } continue; }
				if (_t[_p] == '}') { ++_p; return true; }
				return false;
			}
			return false;
		}
	};

	inline bool Parse(const std::string& text, Value& out)
	{
		Parser p(text);
		return p.Parse(out);
	}
}
