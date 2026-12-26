//                                                    
// ,--.   ,--.                                        
// `--'   |  ,---.     ,--,--.   ,--.  ,--.    ,---.  
// ,--.   |  .-.  |   ' ,-.  |    \  `'  /    (  .-'  
// |  |   |  | |  |   \ '-'  |     \    /     .-'  `) 
// `--'   `--' `--'    `--`--'      `--'      `----'  
//
//
// geometry.cpp
// gl4metal
//
// Created by ihavs on 22.12.26.
// 

#include "geometry.h"

#include <glslang/Public/ShaderLang.h>
#include <glslang/Public/ResourceLimits.h>

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <sstream>

#include <GL/gl.h>
#include <GL/glcorearb.h>

namespace
{

using Tokens = std::vector<std::string>;

struct Failure
{
	std::string message;
};




[[noreturn]] void fail(const std::string &message)
{
	throw Failure{
		message
	};
}


bool isIdentStart(char c)
{
	return std::isalpha((unsigned char)c) || c == '_';
}








bool isIdentChar(char c)
{
	return std::isalnum((unsigned char)c) || c == '_';
}
bool isIdent(const std::string &t)
{
	return !t.empty() && isIdentStart(t[0]);
}


std::string preprocess(EShLanguage stage, const std::string &source, std::string &extensions)
{
	glslang::TShader shader(stage);
	const char *text = source.c_str();
	shader.setStrings(&text, 1);
	shader.setEnvInput(glslang::EShSourceGlsl, stage, glslang::EShClientVulkan, 100);
	shader.setEnvInputVulkanRulesRelaxed();
	shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_0);
	shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_0);
	shader.setPreamble("#undef VULKAN\n");
	std::string out;
	glslang::TShader::ForbidIncluder includer;
	if (!shader.preprocess(GetDefaultResources(), 410, ENoProfile, false, false, EShMsgDefault, &out, includer))fail(std::string("preprocess failed: ") + shader.getInfoLog());

	std::istringstream lines(out);
	std::string line, body;
	while (std::getline(lines, line))
	{
		const size_t first = line.find_first_not_of(" \t\r");
		if (first != std::string::npos && line[first] == '#'){
			if (line.find("extension", first) != std::string::npos && line.find("geometry_shader") == std::string::npos &&
				line.find("gpu_shader4") == std::string::npos && line.find("mesh_shader") == std::string::npos &&
				extensions.find(line) == std::string::npos)
				extensions += line + "\n";
			body += "\n";
			continue;
		}
		body += line + "\n";
	}
	return body;
}








Tokens tokenize(const std::string &s) {
	static const char *const operators[] = { "<<=", ">>=", "++", "--", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=",
		"==", "!=", "<=", ">=", "&&", "||", "^^", "<<", ">>" };
	Tokens out;
	size_t i = 0;
	while (i < s.size()) {
		const char c = s[i];
		if (std::isspace((unsigned char)c))
		{
			++i; continue;
		}
		size_t j = i + 1;
		if (isIdentStart(c)){
			while (j < s.size() && isIdentChar(s[j])) ++j;
		} else if (std::isdigit((unsigned char)c) || (c == '.' && j < s.size() && std::isdigit((unsigned char)s[j]))) {
			const bool hex = c == '0' && j < s.size() && (s[j] == 'x' || s[j] == 'X');
			while (j < s.size() && (isIdentChar(s[j]) || s[j] == '.' ||
				(!hex && (s[j] == '+' || s[j] == '-') && (s[j - 1] == 'e' || s[j - 1] == 'E')))) ++j;
		} else {
			for (const char *op : operators) {
				const size_t n = std::char_traits<char>::length(op);
				if (s.compare(i, n, op) == 0) { j = i + n; break; }
			}
		}
		out.push_back(s.substr(i, j - i));
		i = j;
	}
	return out;
}


std::string join(const Tokens &t, size_t from = 0, size_t to = SIZE_MAX) {
	std::string out;
	for (size_t i = from; i < t.size() && i < to; ++i) {
		out += t[i];
		out += (t[i] == ";" || t[i] == "{" || t[i] == "}") ? "\n" : " ";
	}
	return out;
}





size_t matching(const Tokens &t, size_t open) {
	const std::string &o = t[open];
	const std::string c = o == "(" ? ")" : (o == "[" ? "]" : "}");
	int depth = 0;
	for (size_t i = open; i < t.size(); ++i) {
		if (t[i] == o) ++depth;
		else if (t[i] == c && --depth == 0) return i;
	}
	fail("unbalanced brackets");
}



struct Declarator {
	std::string name;
	std::vector<std::string> dims; 
	
	Tokens init;
};

struct Member {
	Tokens quals;
	std::string type;
	Declarator d;
};

struct Decl {
	enum Kind { Struct, Const, Uniform, Block, In, Out, InBlock, OutBlock, Global, Function, LayoutIn, LayoutOut, Ignore };
	Kind kind = Ignore;
	Tokens toks;
	std::string name;
	std::string type;
	Tokens quals;
	std::vector<std::string> layout;
	Declarator d;
	std::vector<Member> members;
};



bool isQualifier(const std::string &t) {
	static const std::set<std::string> q = { "flat", "smooth", "noperspective", "centroid", "sample", "invariant", "highp", "mediump", "lowp", "precise", "readonly", "writeonly", "coherent", "volatile", "restrict", "patch" };
	return q.count(t) != 0;
}

Declarator parseDeclarator(const Tokens &t, size_t &i) {
	Declarator d;
	if (i >= t.size() || !isIdent(t[i])) fail("unsupported declaration near '" + (i < t.size() ? t[i] : std::string("end")) + "'");
	d.name = t[i++];
	while (i < t.size() && t[i] == "[") {
		const size_t close = matching(t, i);
		d.dims.push_back(join(t, i + 1, close));
		i = close + 1;
	}
	if (i < t.size() && t[i] == "=") {
		++i;
		int depth = 0;
		while (i < t.size() && !(depth == 0 && (t[i] == "," || t[i] == ";"))) {
			if (t[i] == "(" || t[i] == "[" || t[i] == "{") ++depth;
			if (t[i] == ")" || t[i] == "]" || t[i] == "}") --depth;
			d.init.push_back(t[i++]);
		}
	}
	return d;
}

std::vector<Member> parseMembers(const Tokens &t, size_t open, size_t close) {
	std::vector<Member> out;
	size_t i = open + 1;
	while (i < close) {
		Member m;
		while (i < close && (isQualifier(t[i]) || t[i] == "layout")) {
			if (t[i] == "layout") {
				const size_t end = matching(t, i + 1);
				m.quals.insert(m.quals.end(), t.begin() + i, t.begin() + end + 1);
				i = end + 1;
			} else m.quals.push_back(t[i++]);
		}
		m.type = t[i++];
		std::vector<std::string> typeDims;
		while (t[i] == "[") {
			const size_t end = matching(t, i);
			typeDims.push_back(join(t, i + 1, end));
			i = end + 1;
		}
		for (;;) {
			m.d = parseDeclarator(t, i);
			m.d.dims.insert(m.d.dims.end(), typeDims.begin(), typeDims.end());
			out.push_back(m);
			if (t[i] == ",") { ++i; continue; }
			break;
		}
		if (t[i] != ";") fail("unsupported block member syntax");
		++i;
	}
	return out;
}



std::vector<Decl> parse(const Tokens &all) {
	std::vector<Tokens> chunks;
	Tokens current;
	int depth = 0;
	bool functionBody = false;
	for (const std::string &t : all) {
		if (t == "{") {
			if (depth == 0) functionBody = !current.empty() && current.back() == ")";
			++depth;
		}
		if (t == "(" || t == "[") ++depth;
		if (t == ")" || t == "]") --depth;
		current.push_back(t);
		if (t == "}") --depth;
		if (depth == 0 && (t == ";" || (t == "}" && functionBody))) {
			chunks.push_back(current);
			current.clear();
			functionBody = false;
		}
	}
	if (!current.empty()) fail("unterminated declaration at end of shader");

	std::vector<Decl> out;
	for (const Tokens &t : chunks) {
		Decl base;
		base.toks = t;
		if (t.size() < 2) continue;
		if (t[0] == "precision") continue;

		size_t i = 0;
		std::string storage;
		while (i < t.size()) {
			if (t[i] == "layout" && i + 1 < t.size() && t[i + 1] == "(") {
				const size_t end = matching(t, i + 1);
				base.layout.insert(base.layout.end(), t.begin() + i + 2, t.begin() + end);
				base.layout.push_back(",");
				i = end + 1;
			} else if (isQualifier(t[i])) {
				base.quals.push_back(t[i++]);
			} else if (t[i] == "in" || t[i] == "out" || t[i] == "uniform" || t[i] == "buffer" || t[i] == "const" || t[i] == "shared") {
				storage = t[i++];
			} else break;
		}
		if (i >= t.size()) fail("unsupported declaration");
		if (t[i] == ";") {
			if (storage == "in") base.kind = Decl::LayoutIn;
			else if (storage == "out") base.kind = Decl::LayoutOut;
			else continue;
			out.push_back(base);
			continue;
		}

		if (t.back() == "}") {
			size_t p = i;
			while (p < t.size() && t[p] != "(") ++p;
			if (p == 0 || p >= t.size()) fail("unsupported function definition");
			base.kind = Decl::Function;
			base.name = t[p - 1];
			out.push_back(base);
			continue;
		}

		if (t[i] == "struct") {
			const size_t close = matching(t, i + 2);
			if (close + 2 != t.size()) fail("a struct declared together with variables is not supported in geometry programs");
			base.kind = Decl::Struct;
			base.name = t[i + 1];
			out.push_back(base);
			continue;
		}

		if (i + 1 < t.size() && t[i + 1] == "{") {
			const size_t close = matching(t, i + 1);
			base.name = t[i];
			base.members = parseMembers(t, i + 1, close);
			size_t j = close + 1;
			if (t[j] != ";") base.d = parseDeclarator(t, j);
			base.kind = storage == "in" ? Decl::InBlock : (storage == "out" ? Decl::OutBlock : Decl::Block);
			if (base.name != "gl_PerVertex") out.push_back(base);
			continue;
		}

		base.type = t[i++];
		std::vector<std::string> typeDims;
		while (i < t.size() && t[i] == "[") {
			const size_t end = matching(t, i);
			typeDims.push_back(join(t, i + 1, end));
			i = end + 1;
		}
		if (i + 1 < t.size() && t[i + 1] == "(") {
			base.kind = Decl::Function;
			base.name = t[i];
			out.push_back(base);
			continue;
		}
		if (i >= t.size() || t[i] == ";") continue;
		for (;;) {
			Decl v = base;
			v.d = parseDeclarator(t, i);
			v.d.dims.insert(v.d.dims.end(), typeDims.begin(), typeDims.end());
			v.name = v.d.name;
			v.kind = storage == "in" ? Decl::In : storage == "out" ? Decl::Out : storage == "uniform" ? Decl::Uniform: storage == "const" ? Decl::Const : Decl::Global;
			v.toks.clear();
			for (size_t k = 0; k < t.size(); ++k) {
				if (t[k] == base.type) { v.toks.assign(t.begin(), t.begin() + k + 1); break; }
			}
			v.toks.push_back(v.d.name);
			for (const std::string &dim : v.d.dims) {
				v.toks.push_back("[");
				if (!dim.empty()) { Tokens inner = tokenize(dim); v.toks.insert(v.toks.end(), inner.begin(), inner.end()); }
				v.toks.push_back("]");
			}
			if (!v.d.init.empty()) { v.toks.push_back("="); v.toks.insert(v.toks.end(), v.d.init.begin(), v.d.init.end()); }
			v.toks.push_back(";");
			out.push_back(v);
			if (i < t.size() && t[i] == ",")
			{
				++i; continue;
			
			}
			break;
		}
	}
	return out;
}



bool isShared(const Decl &d) {
	return d.kind == Decl::Struct || d.kind == Decl::Const || d.kind == Decl::Uniform || d.kind == Decl::Block;
}


std::string canonical(const Decl &d) {
	std::string out;
	for (const std::string &t : d.toks)
		if (t != "highp" && t != "mediump" && t != "lowp") out += t + " ";
	return out;
}

std::set<std::string> declaredNames(const Decl &d) {
	std::set<std::string> out;
	if (d.kind == Decl::Block || d.kind == Decl::InBlock || d.kind == Decl::OutBlock) {
		if (!d.d.name.empty()) out.insert(d.d.name);
		else for (const Member &m : d.members) out.insert(m.d.name);
	} else if (!d.name.empty()) out.insert(d.name);
	return out;
}



void rename(Tokens &t, const std::map<std::string, std::string> &names, bool isStructBody = false) {
	for (size_t i = 0; i < t.size(); ++i) {
		if (i > 0 && t[i - 1] == ".") continue;
		if (isStructBody && i > 2 && i + 1 < t.size() && (t[i + 1] == ";" || t[i + 1] == "," || t[i + 1] == "[") &&(isIdent(t[i - 1]) || t[i - 1] == "," || t[i - 1] == "]")) continue;
		auto found = names.find(t[i]);
		if (found != names.end()) t[i] = found->second;
	}
}



int intValue(const std::string &text, const std::map<std::string, int> &constants) {
	std::string s;
	for (char c : text) if (!std::isspace((unsigned char)c)) s += c;
	while (!s.empty() && (s.back() == 'u' || s.back() == 'U')) s.pop_back();
	if (!s.empty() && s.find_first_not_of("0123456789") == std::string::npos && s.size() < 7) return std::stoi(s);
	auto found = constants.find(s);
	if (found != constants.end()) return found->second;
	fail("array size or layout value '" + text + "' must be a literal or a const int");
}

struct Leaf {
	std::string key;
	std::string path;
	std::string type;
	std::string quals;
};



void expandLeaves(const std::string &key, const std::string &path, const std::string &type,
	std::vector<std::string> dims, const std::string &quals, const std::map<std::string, int> &constants,
	std::vector<Leaf> &out) {
	if (!dims.empty()) {
		const int n = intValue(dims[0], constants);
		dims.erase(dims.begin());
		for (int i = 0; i < n; ++i) {
			const std::string at = "[" + std::to_string(i) + "]";
			expandLeaves(key + at, path + at, type, dims, quals, constants, out);
		}
		return;
	}
	if (type.compare(0, 3, "mat") == 0 && type.size() >= 4) {
		const int columns = type[3] - '0';
		const int rows = type.size() == 6 ? type[5] - '0' : columns;
		for (int i = 0; i < columns; ++i) {
			const std::string at = "[" + std::to_string(i) + "]";
			out.push_back({ key + at, path + at, "vec" + std::to_string(rows), quals });
		}
		return;
	}
	static const std::set<std::string> plain = { "float", "int", "uint", "vec2", "vec3", "vec4","ivec2", "ivec3", "ivec4", "uvec2", "uvec3", "uvec4" };
	if (!plain.count(type)) fail("varying '" + key + "' has unsupported type " + type + " (struct/double varyings are not supported)");
	out.push_back({ key, path, type, quals });
}

std::string interpolation(const Tokens &quals) {
	std::string out;
	for (const std::string &q : quals)if (q == "flat" || q == "smooth" || q == "noperspective" || q == "centroid" || q == "sample") out += q + " ";
	return out;
}

std::vector<Leaf> leavesOf(const Decl &d, const std::map<std::string, int> &constants) {
	std::vector<Leaf> out;
	if (d.kind == Decl::In || d.kind == Decl::Out) {
		expandLeaves(d.name, d.name, d.type, d.d.dims, interpolation(d.quals), constants, out);
		return out;
	}
	for (const Member &m : d.members) {
		const std::string quals = interpolation(d.quals) + interpolation(m.quals);
		const std::string key = d.name + "." + m.d.name;
		if (d.d.name.empty()) {
			expandLeaves(key, m.d.name, m.type, m.d.dims, quals, constants, out);
		} else if (d.d.dims.empty()) {
			expandLeaves(key, d.d.name + "." + m.d.name, m.type, m.d.dims, quals, constants, out);
		} else fail("arrayed interface block '" + d.name + "' is not supported here");
	}
	return out;
}

std::string memberList(const Decl &d) {
	std::string out;
	for (const Member &m : d.members) {
		out += "  " + m.type + " " + m.d.name;
		for (const std::string &dim : m.d.dims) out += "[" + dim + "]";
		out += ";\n";
	}
	return out;
}

std::string variableDecl(const std::string &type, const std::string &name, const std::vector<std::string> &dims) {
	std::string out = type + " " + name;
	for (const std::string &dim : dims) out += "[" + dim + "]";
	return out + ";\n";
}

std::map<std::string, int> collectConstants(const std::vector<Decl> &decls) {
	std::map<std::string, int> out;
	for (const Decl &d : decls) {
		if (d.kind != Decl::Const || (d.type != "int" && d.type != "uint") || d.d.init.size() != 1) continue;
		const std::string &v = d.d.init[0];
		if (std::isdigit((unsigned char)v[0]) && v.find_first_not_of("0123456789uU") == std::string::npos && v.size() < 7)
			out[d.name] = std::stoi(v);
	}
	return out;
}

int explicitLocation(const Decl &d, const std::map<std::string, int> &constants) {
	for (size_t i = 0; i + 2 < d.layout.size(); ++i)
		if (d.layout[i] == "location" && d.layout[i + 1] == "=") return intValue(d.layout[i + 2], constants);
	return -1;
}

const char *const fetchHelpers = R"(
float gl4mToF(uint r, uint t, bool n) {
  if (t == 0u) return uintBitsToFloat(r);
  if (t == 1u) return unpackHalf2x16(r).x;
  if (t == 2u) { float v = float(bitfieldExtract(int(r), 0, 8)); return n ? max(v / 127.0, -1.0) : v; }
  if (t == 3u) return n ? float(r) / 255.0 : float(r);
  if (t == 4u) { float v = float(bitfieldExtract(int(r), 0, 16)); return n ? max(v / 32767.0, -1.0) : v; }
  if (t == 5u) return n ? float(r) / 65535.0 : float(r);
  if (t == 6u) return n ? max(float(int(r)) / 2147483647.0, -1.0) : float(int(r));
  return n ? float(r) / 4294967295.0 : float(r);
}
int gl4mToI(uint r, uint t) {
  if (t == 2u) return bitfieldExtract(int(r), 0, 8);
  if (t == 4u) return bitfieldExtract(int(r), 0, 16);
  return int(r);
}
uint gl4mSize(uint t) { return (t == 2u || t == 3u) ? 1u : ((t == 1u || t == 4u || t == 5u) ? 2u : 4u); }
vec4 gl4mPacked(uint r, bool isSigned, bool n) {
  vec4 v;
  if (isSigned) {
    int s = int(r);
    v = vec4(bitfieldExtract(s, 0, 10), bitfieldExtract(s, 10, 10), bitfieldExtract(s, 20, 10), bitfieldExtract(s, 30, 2));
    if (n) v = max(v / vec4(511.0, 511.0, 511.0, 1.0), vec4(-1.0));
  } else {
    v = vec4(r & 1023u, (r >> 10) & 1023u, (r >> 20) & 1023u, r >> 30);
    if (n) v /= vec4(1023.0, 1023.0, 1023.0, 3.0);
  }
  return v;
}
)";

std::string attributeFetch(size_t index, const GeometryAttrib &a) {
	const std::string i = std::to_string(index);
	std::string s;
	s += "layout(std430, binding = " + std::to_string(64 + index) + ") readonly buffer Gl4mIA" + i + " { uint gl4mA" + i + "[]; };\n";
	s += "uint gl4mRead" + i + "(uint o, uint size) {\n"
		"  uint s = (o & 3u) * 8u;\n"
		"  uint w = gl4mA" + i + "[o >> 2] >> s;\n"
		"  if (s != 0u && (o & 3u) + size > 4u) w |= gl4mA" + i + "[(o >> 2) + 1u] << (32u - s);\n"
		"  return size == 4u ? w : (w & ((1u << (size * 8u)) - 1u));\n"
		"}\n";
	const std::string result = a.isInteger ? (a.isUnsigned ? "uvec4" : "ivec4") : "vec4";
	s += result + " gl4mFetch" + i + "(uint vertex, uint instance) {\n";
	s += "  uvec4 p = gl4mP.attribs[" + i + "];\n";
	s += "  uint e = p.w != 0u ? instance / p.w : vertex;\n";
	s += "  uint o = p.x + e * p.y;\n";
	s += "  uint t = p.z & 15u, c = (p.z >> 4) & 7u, z = gl4mSize(t);\n";
	s += "  " + result + " v = " + result + "(0, 0, 0, 1);\n";
	if (!a.isInteger) {
		s += "  bool n = (p.z & 128u) != 0u;\n";
		s += "  if (t >= 8u) v = gl4mPacked(gl4mRead" + i + "(o, 4u), t == 8u, n);\n";
		s += "  else for (uint k = 0u; k < c; ++k) v[k] = gl4mToF(gl4mRead" + i + "(o + k * z, z), t, n);\n";
		s += "  if ((p.z & 256u) != 0u) v = v.zyxw;\n";
	} else if (a.isUnsigned) {
		s += "  for (uint k = 0u; k < c; ++k) v[k] = uint(gl4mToI(gl4mRead" + i + "(o + k * z, z), t));\n";
	} else {
		s += "  for (uint k = 0u; k < c; ++k) v[k] = gl4mToI(gl4mRead" + i + "(o + k * z, z), t);\n";
	}
	s += "  return v;\n}\n";
	return s;
}



std::string rewriteFragment(const std::string &fragmentSource, const std::map<std::string, int> &locations,
	const std::vector<Leaf> &meshOutputs) {
	std::string extensions;
	const std::vector<Decl> decls = parse(tokenize(preprocess(EShLangFragment, fragmentSource, extensions)));
	const std::map<std::string, int> constants = collectConstants(decls);
	std::string body, load;
	for (const Decl &d : decls) {
		if (d.kind != Decl::In && d.kind != Decl::InBlock) {
			Tokens t = d.toks;
			if (d.kind == Decl::Function && d.name == "main") rename(t, { { "main", "gl4mFsMain" } });
			body += join(t);
			continue;
		}
		if (d.kind == Decl::In && d.name.compare(0, 3, "gl_") == 0) { body += join(d.toks); continue; }
		std::vector<Leaf> leaves = leavesOf(d, constants);
		if (d.kind == Decl::In) {
			body += variableDecl(d.type, d.name, d.d.dims);
		} else if (!d.d.name.empty()) {
			body += "struct gl4mF_" + d.name + " {\n" + memberList(d) + "};\n";
			body += variableDecl("gl4mF_" + d.name, d.d.name, d.d.dims);
		} else {
			for (const Member &m : d.members) body += variableDecl(m.type, m.d.name, m.d.dims);
		}
		for (const Leaf &leaf : leaves) {
			auto found = locations.find(leaf.key);
			if (found == locations.end()) continue;
			const Leaf *source = nullptr;
			for (const Leaf &o : meshOutputs) if (o.key == leaf.key) source = &o;
			if (source->type != leaf.type) fail("varying '" + leaf.key + "' differs in type between geometry and fragment shader");
			std::string quals = leaf.quals;
			const bool integral = leaf.type[0] == 'i' || leaf.type[0] == 'u';
			if (integral && quals.find("flat") == std::string::npos) quals += "flat ";
			const std::string name = "gl4mf_in" + std::to_string(found->second);
			body += "layout(location = " + std::to_string(found->second) + ") " + quals + "in " + leaf.type + " " + name + ";\n";
			load += "  " + leaf.path + " = " + name + ";\n";
		}
	}
	return "#version 460 core\n" + extensions + body + "void main() {\n" + load + "  gl4mFsMain();\n}\n";
}




void build(const std::string &vertexSource, const std::string &geometrySource, const std::string &fragmentSource,
	std::string &meshSource, std::string &newFragmentSource, GeometryShaderInfo &info) {
	std::string extensions;
	std::vector<Decl> vs = parse(tokenize(preprocess(EShLangVertex, vertexSource, extensions)));
	std::vector<Decl> gs = parse(tokenize(preprocess(EShLangGeometry, geometrySource, extensions)));
	std::map<std::string, int> constants = collectConstants(vs);
	for (const auto &c : collectConstants(gs)) constants[c.first] = c.second;

	
	//
	bool haveMaxVertices = false;
	for (const Decl &d : gs) {
		if (d.kind != Decl::LayoutIn && d.kind != Decl::LayoutOut) continue;
		for (size_t i = 0; i < d.layout.size(); ++i) {
			const std::string &q = d.layout[i];
			auto value = [&]() {
				if (i + 2 >= d.layout.size() || d.layout[i + 1] != "=") fail("malformed layout qualifier " + q);
				return intValue(d.layout[i + 2], constants);
			};
			if (d.kind == Decl::LayoutIn) {
				if (q == "points") { info.inputType = GL_POINTS; info.inputVertices = 1; }
				else if (q == "lines") { info.inputType = GL_LINES; info.inputVertices = 2; }
				else if (q == "lines_adjacency") { info.inputType = GL_LINES_ADJACENCY; info.inputVertices = 4; }
				else if (q == "triangles") { info.inputType = GL_TRIANGLES; info.inputVertices = 3; }
				else if (q == "triangles_adjacency") { info.inputType = GL_TRIANGLES_ADJACENCY; info.inputVertices = 6; }
				else if (q == "invocations") info.invocations = (uint32_t)value();
			} else {
				if (q == "points") info.outputType = GL_POINTS;
				else if (q == "line_strip") info.outputType = GL_LINE_STRIP;
				else if (q == "triangle_strip") info.outputType = GL_TRIANGLE_STRIP;
				else if (q == "max_vertices") { info.verticesOut = (uint32_t)value(); haveMaxVertices = true; }
				else if (q == "stream" && value() != 0) fail("geometry streams are not supported");
			}
		}
	}
	if (info.inputType == 0xFFFFFFFFu || info.outputType == 0xFFFFFFFFu || !haveMaxVertices)
		fail("geometry shader must declare input primitive, output primitive and max_vertices");
	if (info.verticesOut == 0 || info.verticesOut > 256) fail("max_vertices must be 1...256 (Metal meshlet limit)");
	if (info.invocations == 0 || info.invocations > 32) fail("invocations must be 1...32");

	for (const std::vector<Decl> *stage : { &vs, &gs }) {
		for (const Decl &d : *stage) {
			for (const std::string &t : d.toks) {
				if (t == "gl_Layer" || t == "gl_ViewportIndex") fail("layered rendering (gl_Layer / gl_ViewportIndex) is not supported yet");
				if (t == "gl_ClipDistance" || t == "gl_CullDistance") fail("gl_ClipDistance / gl_CullDistance are not supported in geometry programs");
				if (t == "EmitStreamVertex" || t == "EndStreamPrimitive") fail("geometry streams are not supported");
			}
		}
	}

	




	std::map<std::string, const Decl *> gsShared, vsUniforms;
	std::set<std::string> gsNames;
	for (const Decl &d : gs) {
		if (isShared(d)) gsShared[d.name] = &d;
		for (const std::string &n : declaredNames(d)) gsNames.insert(n);
	}
	std::set<std::string> sharedByBoth;
	std::map<std::string, std::string> vsRename = {
		{ "main", "gl4mvMain" }, { "gl_Position", "gl4mvPosition" }, { "gl_PointSize", "gl4mvPointSize" },
		{ "gl_VertexID", "gl4mvVertexID" }, { "gl_VertexIndex", "gl4mvVertexID" },
		{ "gl_InstanceID", "gl4mvInstanceID" }, { "gl_InstanceIndex", "gl4mvInstanceID" } };
	const auto prefixed = [](const std::string &prefix, const std::string &name) {
		return prefix + (name[0] == '_' ? "X" : "") + name;
	};
	for (const Decl &d : vs) {
		if (d.kind == Decl::Uniform || d.kind == Decl::Block) {
			for (const std::string &n : declaredNames(d)) vsUniforms[n] = &d;
			auto other = gsShared.find(d.name);
			if (other != gsShared.end()) {
				if (canonical(*other->second) != canonical(d)) fail("'" + d.name + "' is declared differently in the vertex and geometry shaders");
				sharedByBoth.insert(d.name);
			}
			continue;
		}
		if (d.kind == Decl::Struct || d.kind == Decl::Const) {
			auto other = gsShared.find(d.name);
			if (other != gsShared.end() && canonical(*other->second) == canonical(d)) sharedByBoth.insert(d.name);
			else if (gsNames.count(d.name)) vsRename[d.name] = prefixed("gl4mu", d.name);
			continue;
		}
		if (d.kind == Decl::OutBlock || d.kind == Decl::InBlock || d.kind == Decl::In || d.kind == Decl::Out ||
			d.kind == Decl::Global || d.kind == Decl::Function) {
			for (const std::string &n : declaredNames(d)) if (n != "main") vsRename[n] = prefixed("gl4mu", n);
		}
	}
	std::map<std::string, std::string> gsRename = {
		{ "main", "gl4mGsMain" }, { "gl_in", "gl4mIn" }, { "gl_Position", "gl4mPos" }, { "gl_PointSize", "gl4mPsize" },
		{ "gl_PrimitiveIDIn", "gl4mPrimIn" }, { "gl_PrimitiveID", "gl4mPrimOut" }, { "gl_InvocationID", "gl4mInv" },
		{ "EmitVertex", "gl4mEmit" }, { "EndPrimitive", "gl4mEnd" } };
	for (const Decl &d : gs) {
		if (isShared(d)) continue;
		for (const std::string &n : declaredNames(d))
			if (vsUniforms.count(n)) gsRename[n] = prefixed("gl4mg", n);
	}
	const std::string N = std::to_string(info.inputVertices);
	std::string shared, vertex, fetch, loadAttributes;
	std::vector<const Decl *> vsOutputs;
	shared += "struct gl4mPerVertex { vec4 pos; float psize; };\n";
	for (const Decl &d : vs) {
		Tokens t = d.toks;
		rename(t, vsRename, d.kind == Decl::Struct);
		if (isShared(d)) { shared += join(t); continue; }
		if (d.kind == Decl::In) {
			if (!d.d.dims.empty() || d.type.compare(0, 3, "mat") == 0)
				fail("matrix/array vertex attribute '" + d.name + "' is not supported in geometry programs");
			GeometryAttrib a;
			a.name = d.name;
			a.isUnsigned = d.type == "uint" || d.type[0] == 'u';
			a.isInteger = a.isUnsigned || d.type == "int" || d.type[0] == 'i';
			a.vecsize = std::isdigit((unsigned char)d.type.back()) ? d.type.back() - '0' : 1;
			a.location = explicitLocation(d, constants);
			if (info.attribs.size() >= 16) fail("more than 16 vertex attributes");
			const size_t index = info.attribs.size();
			info.attribs.push_back(a);
			const std::string name = vsRename.at(d.name);
			vertex += variableDecl(d.type, name, {});
			static const char *const swizzle[] = { "", ".x", ".xy", ".xyz", "" };
			loadAttributes += "  " + name + " = " + d.type + "(gl4mFetch" + std::to_string(index) +
				"(vertex, instance)" + swizzle[a.vecsize] + ");\n";
			fetch += attributeFetch(index, a);
		} else if (d.kind == Decl::Out) {
			vsOutputs.push_back(&d);
			vertex += variableDecl(d.type, vsRename.at(d.name), d.d.dims);
		} else if (d.kind == Decl::OutBlock) {
			vsOutputs.push_back(&d);
			if (d.d.name.empty()) {
				for (const Member &m : d.members) vertex += variableDecl(m.type, vsRename.at(m.d.name), m.d.dims);
			} else {
				if (!d.d.dims.empty()) fail("arrayed vertex output block");
				vertex += "struct gl4mvB_" + d.name + " {\n" + memberList(d) + "};\n";
				vertex += variableDecl("gl4mvB_" + d.name, vsRename.at(d.d.name), {});
			}
		} else if (d.kind == Decl::Global || d.kind == Decl::Function) {
			vertex += join(t);
		}
	}
	std::string gsOutputs, gsBody, copyInputs;
	std::vector<Leaf> outputs;
	bool writesPrimitiveId = false;
	for (const Decl &d : gs)
		for (const std::string &t : d.toks) if (t == "gl_PrimitiveID") writesPrimitiveId = true;

	for (const Decl &d : gs) {
		Tokens t = d.toks;
		rename(t, gsRename, d.kind == Decl::Struct);
		for (size_t i = 0; i + 1 < t.size(); ++i) {
			if (t[i] != ".") continue;
			if (t[i + 1] == "gl_Position") t[i + 1] = "pos";
			else if (t[i + 1] == "gl_PointSize") t[i + 1] = "psize";
		}
		if (isShared(d)) {
			if (!sharedByBoth.count(d.name)) shared += join(t);
			continue;
		}
		const auto local = [&](const std::string &n) {
			auto found = gsRename.find(n);
			return found == gsRename.end() ? n : found->second;
		};
		if (d.kind == Decl::In) {
			if (d.name.compare(0, 3, "gl_") == 0) continue;
			if (d.d.dims.empty()) fail("geometry input '" + d.name + "' must be an array");
			std::vector<std::string> dims = d.d.dims;
			dims[0] = N;
			gsBody += variableDecl(d.type, local(d.name), dims);
			const int location = explicitLocation(d, constants);
			for (const Decl *o : vsOutputs) {
				if (o->kind != Decl::Out) continue;
				const int outLocation = explicitLocation(*o, constants);
				const bool match = (location >= 0 && outLocation >= 0) ? location == outLocation : o->name == d.name;
				if (match) copyInputs += "    " + local(d.name) + "[gl4mV] = " + vsRename.at(o->name) + ";\n";
			}
		} else if (d.kind == Decl::InBlock) {
			if (d.d.name.empty() || d.d.dims.empty()) fail("geometry input block '" + d.name + "' must be an array instance");
			gsBody += "struct gl4mgB_" + d.name + " {\n" + memberList(d) + "};\n";
			gsBody += variableDecl("gl4mgB_" + d.name, local(d.d.name), { N });
			for (const Decl *o : vsOutputs) {
				if (o->kind != Decl::OutBlock || o->name != d.name) continue;
				for (const Member &m : d.members)
					for (const Member &om : o->members)
						if (om.d.name == m.d.name) copyInputs += "    " + local(d.d.name) + "[gl4mV]." + m.d.name + " = " +(o->d.name.empty() ? vsRename.at(om.d.name) : vsRename.at(o->d.name) + "." + om.d.name) + ";\n";
			}
		} else if (d.kind == Decl::Out) {
			if (d.name.compare(0, 3, "gl_") == 0) continue;
			gsOutputs += variableDecl(d.type, local(d.name), d.d.dims);
			std::vector<Leaf> leaves = leavesOf(d, constants);
			for (Leaf &leaf : leaves) {
				leaf.path = local(d.name) + leaf.path.substr(d.name.size());
				outputs.push_back(leaf);
			}
		} else if (d.kind == Decl::OutBlock) {
			if (d.d.name.empty()) {
				for (const Member &m : d.members) gsOutputs += variableDecl(m.type, m.d.name, m.d.dims);
			} else {
				gsOutputs += "struct gl4mgO_" + d.name + " {\n" + memberList(d) + "};\n";
				gsOutputs += variableDecl("gl4mgO_" + d.name, d.d.name, d.d.dims);
			}
			const std::vector<Leaf> leaves = leavesOf(d, constants);
			outputs.insert(outputs.end(), leaves.begin(), leaves.end());
		} else if (d.kind == Decl::Global || d.kind == Decl::Function) {
			gsBody += join(t);
		}
	}
	//size
	const uint32_t V = info.verticesOut;
	const uint32_t P = info.outputType == GL_POINTS ? V: info.outputType == GL_LINE_STRIP ? (V > 1 ? V - 1 : 1) : (V > 2 ? V - 2 : 1);
	const uint32_t vertexBytes = 16u * (1u + (uint32_t)outputs.size());
	uint32_t K = std::min(128u, std::min(256u / V, 256u / P));
	K = std::max(1u, std::min(K, 30000u / (V * vertexBytes)));
	info.itemsPerGroup = K;

	const bool points = info.outputType == GL_POINTS, lines = info.outputType == GL_LINE_STRIP;
	const std::string sV = std::to_string(V), sP = std::to_string(P), sK = std::to_string(K), sI = std::to_string(info.invocations);

	std::map<std::string, int> locations;
	std::string meshDecls, stores, copies;
	for (size_t i = 0; i < outputs.size(); ++i) {
		const Leaf &o = outputs[i];
		const std::string n = std::to_string(i);
		locations[o.key] = (int)i;
		std::string quals = o.quals;
		if ((o.type[0] == 'i' || o.type[0] == 'u') && quals.find("flat") == std::string::npos) quals += "flat ";
		meshDecls += "layout(location = " + n + ") " + quals + "out " + o.type + " gl4mo" + n + "[];\n";
		meshDecls += o.type + " gl4ms" + n + "[" + sV + "];\n";
		stores += "  gl4ms" + n + "[gl4mN] = " + o.path + ";\n";
		copies += "    gl4mo" + n + "[gl4mBase + gl4mI] = gl4ms" + n + "[gl4mI];\n";
	}

	std::string helpers = "vec4 gl4mPos = vec4(0.0); float gl4mPsize = 1.0;\n"
		"int gl4mPrimIn = 0; int gl4mPrimOut = 0; int gl4mInv = 0;\n"
		"gl4mPerVertex gl4mIn[" + N + "];\n"
		"int gl4mN = 0; int gl4mStart = 0; int gl4mNP = 0;\n"
		"vec4 gl4mSPos[" + sV + "]; float gl4mSSize[" + sV + "];\n" +
		(writesPrimitiveId ? "int gl4mSPrim[" + sP + "];\n" : std::string()) +
		(points ? "uint" : lines ? "uvec2" : "uvec3") + " gl4mSIndex[" + sP + "];\n";
	std::string emit = "void gl4mEmit() {\n  if (gl4mN >= " + sV + ") return;\n"
		"  gl4mSPos[gl4mN] = gl4mPos; gl4mSSize[gl4mN] = gl4mPsize;\n" + stores + "  ++gl4mN;\n";
	const std::string record = writesPrimitiveId ? " gl4mSPrim[gl4mNP] = gl4mPrimOut;" : "";
	if (points) {
		emit += "  gl4mSIndex[gl4mNP] = uint(gl4mN - 1);" + record + " ++gl4mNP;\n";
	} else if (lines) {
		emit += "  if (gl4mN - gl4mStart >= 2) { gl4mSIndex[gl4mNP] = uvec2(gl4mN - 1, gl4mN - 2);" + record + " ++gl4mNP; }\n";
	} else {
		emit += "  if (gl4mN - gl4mStart >= 3) {\n"
			"    uint a = uint(gl4mN - 3), b = uint(gl4mN - 2), c = uint(gl4mN - 1);\n"
			"    gl4mSIndex[gl4mNP] = ((gl4mN - gl4mStart - 3) & 1) == 0 ? uvec3(c, a, b) : uvec3(c, b, a);" + record + "\n"
			"    ++gl4mNP;\n  }\n";
	}
	emit += "}\nvoid gl4mEnd() { gl4mStart = gl4mN; }\n";

	const std::string totalV = std::to_string(K * V), totalP = std::to_string(K * P);
	std::string mesh = "#version 460 core\n#extension GL_EXT_mesh_shader : require\n" + extensions;
	mesh += "layout(local_size_x = " + sK + ") in;\n";
	mesh += std::string("layout(") + (points ? "points" : lines ? "lines" : "triangles") +
		", max_vertices = " + totalV + ", max_primitives = " + totalP + ") out;\n";
	mesh += shared;
	mesh += "layout(std430, binding = 81) readonly buffer Gl4mIParams { uint firstItem; uint itemCount; uint instanceFirst; uint flags;"
		" uint firstVertex; uint pad0; uint pad1; uint pad2; uvec4 attribs[16]; } gl4mP;\n";
	mesh += "layout(std430, binding = 80) readonly buffer Gl4mIIdx { uint gl4mIdx[]; };\n";
	mesh += fetchHelpers + fetch;
	mesh += "vec4 gl4mvPosition = vec4(0.0); float gl4mvPointSize = 1.0; int gl4mvVertexID = 0; int gl4mvInstanceID = 0;\n";
	mesh += vertex;
	mesh += gsOutputs + helpers + meshDecls + emit + gsBody;
	mesh += "void gl4mLoadVertex(uint vertex, uint instance) {\n  gl4mvVertexID = int(vertex);\n  gl4mvInstanceID = int(instance);\n"
		"  gl4mvPosition = vec4(0.0); gl4mvPointSize = 1.0;\n" + loadAttributes + "}\n";
	mesh += "void main() {\n";
	mesh += "  SetMeshOutputsEXT(" + totalV + ", " + totalP + ");\n";
	mesh += "  uint gl4mSlot = gl_LocalInvocationIndex;\n";
	mesh += "  uint gl4mItem = gl4mP.firstItem + gl_WorkGroupID.x * " + sK + "u + gl4mSlot;\n";
	mesh += "  uint gl4mInstance = gl4mP.instanceFirst + gl_WorkGroupID.y;\n";
	mesh += "  if (gl4mItem < gl4mP.itemCount) {\n";
	mesh += "    uint gl4mPrim = gl4mItem / " + sI + "u;\n";
	mesh += "    gl4mPrimIn = int(gl4mPrim); gl4mInv = int(gl4mItem % " + sI + "u);\n";
	mesh += "    for (int gl4mV = 0; gl4mV < " + N + "; ++gl4mV) {\n";
	mesh += "      uint gl4mE = gl4mPrim * " + N + "u + uint(gl4mV);\n";
	mesh += "      uint gl4mVertex = (gl4mP.flags & 1u) != 0u ? gl4mIdx[gl4mE] : gl4mP.firstVertex + gl4mE;\n";
	mesh += "      gl4mLoadVertex(gl4mVertex, gl4mInstance);\n      gl4mvMain();\n";
	mesh += "      gl4mIn[gl4mV].pos = gl4mvPosition; gl4mIn[gl4mV].psize = gl4mvPointSize;\n";
	mesh += copyInputs;
	mesh += "    }\n    gl4mGsMain();\n  }\n";
	mesh += "  uint gl4mBase = gl4mSlot * " + sV + "u;\n";
	mesh += "  for (int gl4mI = 0; gl4mI < " + sV + "; ++gl4mI) {\n";
	mesh += "    vec4 gl4mClip = gl4mI < gl4mN ? gl4mSPos[gl4mI] : vec4(2.0, 2.0, 2.0, 1.0);\n";
	mesh += "    if ((gl4mP.flags & 2u) != 0u) gl4mClip.y = -gl4mClip.y;\n";
	mesh += "    gl4mClip.z = (gl4mClip.z + gl4mClip.w) * 0.5;\n";
	mesh += "    gl_MeshVerticesEXT[gl4mBase + gl4mI].gl_Position = gl4mClip;\n";
	if (points) mesh += "    gl_MeshVerticesEXT[gl4mBase + gl4mI].gl_PointSize = gl4mI < gl4mN ? gl4mSSize[gl4mI] : 1.0;\n";
	mesh += "    if (gl4mI < gl4mN) {\n" + copies + "    }\n  }\n";
	mesh += "  uint gl4mPBase = gl4mSlot * " + sP + "u;\n";
	mesh += "  for (int gl4mI = 0; gl4mI < " + sP + "; ++gl4mI) {\n";
	if (points) mesh += "    gl_PrimitivePointIndicesEXT[gl4mPBase + gl4mI] = gl4mBase + (gl4mI < gl4mNP ? gl4mSIndex[gl4mI] : uint(gl4mI));\n";
	else if (lines) mesh += "    gl_PrimitiveLineIndicesEXT[gl4mPBase + gl4mI] = uvec2(gl4mBase) + (gl4mI < gl4mNP ? gl4mSIndex[gl4mI] : uvec2(0));\n";
	else mesh += "    gl_PrimitiveTriangleIndicesEXT[gl4mPBase + gl4mI] = uvec3(gl4mBase) + (gl4mI < gl4mNP ? gl4mSIndex[gl4mI] : uvec3(0));\n";
	if (writesPrimitiveId) mesh += "    gl_MeshPrimitivesEXT[gl4mPBase + gl4mI].gl_PrimitiveID = gl4mI < gl4mNP ? gl4mSPrim[gl4mI] : 0;\n";
	mesh += "  }\n}\n";

	meshSource = std::move(mesh);
	newFragmentSource = rewriteFragment(fragmentSource, locations, outputs);
}

}

bool buildGeometryEmulation(const std::string &vertexSource, const std::string &geometrySource,
	const std::string &fragmentSource, std::string &meshSource, std::string &newFragmentSource,
	GeometryShaderInfo &info, std::string &error) {
	info = GeometryShaderInfo();
	info.outputType = 0xFFFFFFFFu;
	try {
		info.inputType = 0xFFFFFFFFu;
		build(vertexSource, geometrySource, fragmentSource, meshSource, newFragmentSource, info);
		return true;
	} catch (const Failure &failure) {
		error = "geometry shader emulation: " + failure.message;
	} catch (const std::exception &exception) {
		error = std::string("geometry shader emulation failed: ") + exception.what();
	}
	return false;
}

bool assembleGeometryPrimitives(uint32_t mode, uint32_t inputType, const uint32_t *indices, size_t count,
	bool restart, uint32_t restartIndex, int32_t baseVertex, std::vector<uint32_t> &out) {
	out.clear();
	const bool matches =
		(inputType == GL_POINTS && mode == GL_POINTS) ||
		(inputType == GL_LINES && (mode == GL_LINES || mode == GL_LINE_STRIP || mode == GL_LINE_LOOP)) ||
		(inputType == GL_TRIANGLES && (mode == GL_TRIANGLES || mode == GL_TRIANGLE_STRIP || mode == GL_TRIANGLE_FAN)) ||
		(inputType == GL_LINES_ADJACENCY && mode == GL_LINES_ADJACENCY) ||
		(inputType == GL_TRIANGLES_ADJACENCY && mode == GL_TRIANGLES_ADJACENCY);
	if (!matches) return false;

	size_t begin = 0;
	while (begin < count) {
		size_t end = begin;
		while (end < count && !(restart && indices[end] == restartIndex)) ++end;
		const size_t n = end - begin;
		const auto at = [&](size_t i) { return (uint32_t)((int64_t)indices[begin + i] + baseVertex); };
		const auto add = [&](std::initializer_list<size_t> list) { for (size_t i : list) out.push_back(at(i)); };
		switch (mode) {
			case GL_LINE_STRIP:
			case GL_LINE_LOOP:
				for (size_t i = 0; i + 1 < n; ++i) add({ i, i + 1 });
				if (mode == GL_LINE_LOOP && n > 1) add({ n - 1, 0 });
				break;
			case GL_TRIANGLE_STRIP:
				for (size_t i = 0; i + 2 < n; ++i) {
					if (i & 1) add({ i + 1, i, i + 2 });
					else add({ i, i + 1, i + 2 });
				}
				break;
			case GL_TRIANGLE_FAN:
				for (size_t i = 1; i + 1 < n; ++i) add({ 0, i, i + 1 });
				break;
			default: {
				const size_t size = mode == GL_POINTS ? 1 : mode == GL_LINES ? 2 : mode == GL_TRIANGLES ? 3
					: mode == GL_LINES_ADJACENCY ? 4 : 6;
				for (size_t i = 0; i + size <= n; i += size)
					for (size_t k = 0; k < size; ++k) add({ i + k });
			}
		}
		begin = end + 1;
	}
	return true;
}

//////END/////////////END/////////////END///////
//////END/////////////END/////////////END///////
//////END/////////////END/////////////END///////