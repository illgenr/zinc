/* Copyright 2016-2024 Dimitrij Mijoski
 *
 * This file is part of Nuspell.
 *
 * Nuspell is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * Nuspell is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with Nuspell.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "utils.hxx"
#include "unicode.hxx"

#include <algorithm>
#include <locale>

#ifdef NUSPELL_USE_QT
#include <QByteArray>
#include <QByteArrayView>
#include <QChar>
#include <QLocale>
#include <QString>
#include <QStringDecoder>
#else
#include <unicode/stringoptions.h>
#include <unicode/uchar.h>
#include <unicode/ucnv.h>
#include <unicode/unistr.h>
#include <unicode/ustring.h>
#endif

#if ' ' != 32 || '.' != 46 || 'A' != 65 || 'Z' != 90 || 'a' != 97 || 'z' != 122
#error "Basic execution character set is not ASCII"
#endif

using namespace std;

namespace nuspell {
NUSPELL_BEGIN_INLINE_NAMESPACE

/**
 * @internal
 * @brief Splits string on set of single char seperators.
 *
 * Consecutive separators are treated as separate and will emit empty strings.
 *
 * @deprecated TODO delete this on new major version. it was exported internal
 * symbol, but now it isn't used internally. it was exported for unit_test.
 * @param s string to split.
 * @param sep seperator(s) to split on.
 * @param out vector where separated strings are appended.
 * @return @p out.
 */
auto split_on_any_of(std::string_view, const char*,
                     std::vector<std::string>& out) -> std::vector<std::string>&
{
	return out;
}

auto utf32_to_utf8(std::u32string_view in, std::string& out) -> void
{
	out.clear();
	for (size_t i = 0; i != size(in); ++i) {
		auto cp = in[i];
		auto enc_cp = U8_Encoded_CP(cp);
		out += enc_cp;
	}
}
auto utf32_to_utf8(std::u32string_view in) -> std::string
{
	auto out = string();
	utf32_to_utf8(in, out);
	return out;
}

auto valid_utf8_to_32(std::string_view in, std::u32string& out) -> void
{
	out.clear();
	for (size_t i = 0; i != size(in);) {
		char32_t cp;
		valid_u8_advance_cp(in, i, cp);
		out.push_back(cp);
	}
}
auto valid_utf8_to_32(std::string_view in) -> std::u32string
{
	auto out = u32string();
	valid_utf8_to_32(in, out);
	return out;
}

auto utf8_to_16(std::string_view in) -> std::u16string
{
	auto out = u16string();
	utf8_to_16(in, out);
	return out;
}

#ifdef NUSPELL_USE_QT
bool utf8_to_16(std::string_view in, std::u16string& out)
{
	out.clear();
	out.reserve(in.size());
	for (size_t i = 0; i < in.size();) {
		int32_t cp;
		u8_advance_cp(in, i, cp);
		if (u8_is_cp_error(cp)) {
			out.clear();
			return false;
		}
		if (cp <= 0xFFFF) {
			out.push_back(static_cast<char16_t>(cp));
		}
		else {
			auto u = static_cast<uint32_t>(cp - 0x10000);
			out.push_back(static_cast<char16_t>(0xD800 + (u >> 10)));
			out.push_back(static_cast<char16_t>(0xDC00 + (u & 0x3FF)));
		}
	}
	return true;
}

bool validate_utf8(string_view s)
{
	for (size_t i = 0; i < s.size();) {
		int32_t cp;
		u8_advance_cp(s, i, cp);
		if (u8_is_cp_error(cp))
			return false;
	}
	return true;
}
#else
bool utf8_to_16(std::string_view in, std::u16string& out)
{
	int32_t len;
	auto err = U_ZERO_ERROR;
	u_strFromUTF8(data(out), size(out), &len, data(in), size(in), &err);
	out.resize(len);
	if (err == U_BUFFER_OVERFLOW_ERROR) {
		err = U_ZERO_ERROR;
		u_strFromUTF8(data(out), size(out), &len, data(in), size(in),
		              &err);
	}
	if (U_SUCCESS(err))
		return true;
	out.clear();
	return false;
}

bool validate_utf8(string_view s)
{
	auto err = U_ZERO_ERROR;
	u_strFromUTF8(nullptr, 0, nullptr, data(s), size(s), &err);
	if (err == U_INVALID_CHAR_FOUND)
		return false;
	return err == U_BUFFER_OVERFLOW_ERROR || U_SUCCESS(err);
}
#endif

auto static is_ascii(char c) -> bool
{
	return static_cast<unsigned char>(c) <= 127;
}

auto is_all_ascii(std::string_view s) -> bool
{
	return all_of(begin(s), end(s), is_ascii);
}

auto static widen_latin1(char c) -> char16_t
{
	return static_cast<unsigned char>(c);
}

auto latin1_to_ucs2(std::string_view s) -> std::u16string
{
	u16string ret;
	latin1_to_ucs2(s, ret);
	return ret;
}
auto latin1_to_ucs2(std::string_view s, std::u16string& out) -> void
{
	out.resize(s.size());
	transform(begin(s), end(s), begin(out), widen_latin1);
}

auto static is_surrogate_pair(char16_t c) -> bool
{
	return 0xD800 <= c && c <= 0xDFFF;
}
auto is_all_bmp(std::u16string_view s) -> bool
{
	return none_of(begin(s), end(s), is_surrogate_pair);
}

auto to_upper_ascii(std::string& s) -> void
{
	auto& char_type = use_facet<ctype<char>>(locale::classic());
	char_type.toupper(begin_ptr(s), end_ptr(s));
}

#ifdef NUSPELL_USE_QT
namespace {

auto is_ascii_alpha(char c) -> bool
{
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

auto is_ascii_alnum(char c) -> bool
{
	return is_ascii_alpha(c) || (c >= '0' && c <= '9');
}

auto to_upper_qstring(QString s, const Locale_Type& loc) -> QString
{
	if (loc.turkic)
		s.replace(QChar(u'i'), QChar(u'\u0130'));
	return loc.qlocale.toUpper(s);
}

auto to_lower_qstring(QString s, const Locale_Type& loc) -> QString
{
	if (loc.turkic) {
		s.replace(QChar(u'I'), QChar(u'\u0131'));
		s.replace(QChar(u'\u0130'), QChar(u'i'));
	}
	return loc.qlocale.toLower(s);
}

auto qstring_to_u32(const QString& qs, std::u32string& out) -> void
{
	const auto ucs4 = qs.toUcs4();
	out.resize(static_cast<size_t>(ucs4.size()));
	for (qsizetype k = 0; k < ucs4.size(); ++k)
		out[static_cast<size_t>(k)] = static_cast<char32_t>(ucs4[k]);
}

auto assign_qstring_utf8(const QString& qs, std::string& out) -> void
{
	const auto utf8 = qs.toUtf8();
	out.assign(utf8.constData(), static_cast<size_t>(utf8.size()));
}

auto titlecase_cp_qstring(char32_t cp, const Locale_Type& loc) -> QString
{
	if (loc.turkic && (cp == U'i' || cp == U'\u0130'))
		return QString(QChar(u'\u0130'));
	const auto tc = QChar::toTitleCase(cp);
	if (tc != cp)
		return QString::fromUcs4(&tc, 1);
	const auto single = QString::fromUcs4(&cp, 1);
	const auto up = loc.qlocale.toUpper(single);
	if (up == single)
		return single;
	std::u32string up_u32;
	qstring_to_u32(up, up_u32);
	if (up_u32.empty())
		return single;
	auto res = QString::fromUcs4(&up_u32[0], 1);
	if (up_u32.size() > 1) {
		res += to_lower_qstring(
		    QString::fromUcs4(
		        up_u32.data() + 1,
		        static_cast<qsizetype>(up_u32.size() - 1)),
		    loc);
	}
	return res;
}

auto normalize_encoding_name(const char* enc) -> std::string
{
	if (!enc)
		return {};
	auto sv = std::string_view(enc);
	while (!sv.empty() &&
	       (sv.front() == ' ' || sv.front() == '\t' ||
	        sv.front() == '\r' || sv.front() == '\n')) {
		sv.remove_prefix(1);
	}
	while (!sv.empty() &&
	       (sv.back() == ' ' || sv.back() == '\t' ||
	        sv.back() == '\r' || sv.back() == '\n')) {
		sv.remove_suffix(1);
	}
	if (sv.empty())
		return {};
	auto name = std::string(sv);
	to_upper_ascii(name);
	if (name.compare(0, 10, "MICROSOFT-") == 0)
		name.erase(0, 10);
	if (name == "UTF8")
		return "UTF-8";
	if (name == "LATIN1" || name == "LATIN-1")
		return "ISO-8859-1";
	if (name == "CP1252")
		return "WINDOWS-1252";
	if (name.compare(0, 8, "ISO8859-") == 0)
		name.insert(3, 1, '-');
	return name;
}

auto decode_iso8859_15_byte(unsigned char b) -> char32_t
{
	switch (b) {
	case 0xA4: return 0x20AC;
	case 0xA6: return 0x0160;
	case 0xA8: return 0x0161;
	case 0xB4: return 0x017D;
	case 0xB8: return 0x017E;
	case 0xBC: return 0x0152;
	case 0xBD: return 0x0153;
	case 0xBE: return 0x0178;
	default: return b;
	}
}

auto decode_cp1252_byte(unsigned char b) -> int32_t
{
	if (b < 0x80 || b >= 0xA0)
		return b;
	static constexpr int32_t table[32] = {
	    0x20AC, -1,     0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
	    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, -1,     0x017D, -1,
	    -1,     0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
	    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, -1,     0x017E, 0x0178,
	};
	return table[b - 0x80];
}

template <class MapFn>
auto decode_single_byte_to_utf8(std::string_view in, std::string& out,
                                MapFn map_byte) -> bool
{
	out.clear();
	out.reserve(in.size());
	for (auto ch : in) {
		const auto cp = map_byte(static_cast<unsigned char>(ch));
		if (cp < 0) {
			out.clear();
			return false;
		}
		out += U8_Encoded_CP(static_cast<char32_t>(cp));
	}
	return true;
}

} // namespace

Locale::Locale(const char* name)
{
	if (!name || *name == '\0') {
		qlocale = QLocale::c();
		return;
	}
	auto sv = std::string_view(name);
	if (sv.size() > 156) {
		bogus = true;
		return;
	}
	for (auto c : sv) {
		if (!(is_ascii_alnum(c) || c == '_' || c == '-' || c == '.' ||
		      c == '@')) {
			bogus = true;
			return;
		}
	}
	if (auto at_pos = sv.find('@'); at_pos != sv.npos) {
		auto variant = sv.substr(at_pos + 1);
		if (variant.empty() || variant.find('@') != variant.npos) {
			bogus = true;
			return;
		}
		sv = sv.substr(0, at_pos);
	}
	if (auto dot_pos = sv.find('.'); dot_pos != sv.npos) {
		auto codeset = sv.substr(dot_pos + 1);
		if (codeset.empty() || codeset.find('.') != codeset.npos) {
			bogus = true;
			return;
		}
		sv = sv.substr(0, dot_pos);
	}
	if (sv.empty()) {
		bogus = true;
		return;
	}
	if (sv == "C" || sv == "POSIX") {
		qlocale = QLocale::c();
		return;
	}
	size_t pos = 0;
	bool first_subtag = true;
	std::string lang;
	while (pos <= sv.size()) {
		auto sep = sv.find_first_of("_-", pos);
		auto subtag = (sep == sv.npos) ? sv.substr(pos)
		                               : sv.substr(pos, sep - pos);
		if (subtag.empty() || subtag.size() > 8) {
			bogus = true;
			return;
		}
		if (first_subtag) {
			if (subtag.size() < 2 ||
			    !std::all_of(subtag.begin(), subtag.end(),
			                 is_ascii_alpha)) {
				bogus = true;
				return;
			}
			lang.assign(subtag);
			for (auto& ch : lang) {
				if (ch >= 'A' && ch <= 'Z')
					ch = static_cast<char>(ch - 'A' + 'a');
			}
			first_subtag = false;
		}
		else if (!std::all_of(subtag.begin(), subtag.end(),
		                      is_ascii_alnum)) {
			bogus = true;
			return;
		}
		if (sep == sv.npos)
			break;
		pos = sep + 1;
	}
	turkic = (lang == "tr" || lang == "az" || lang == "crh");
	qlocale = QLocale(QString::fromLatin1(
	    sv.data(), static_cast<qsizetype>(sv.size())));
}
#else
auto static utf32_to_icu(u32string_view in) -> icu::UnicodeString
{
	static_assert(sizeof(UChar32) == sizeof(char32_t));
	return icu::UnicodeString::fromUTF32(
	    reinterpret_cast<const UChar32*>(in.data()), in.size());
}
auto static icu_to_utf32(const icu::UnicodeString& in, std::u32string& out)
    -> bool
{
	out.resize(in.length());
	auto err = U_ZERO_ERROR;
	auto len =
	    in.toUTF32(reinterpret_cast<UChar32*>(out.data()), out.size(), err);
	if (U_SUCCESS(err)) {
		out.erase(len);
		return true;
	}
	out.clear();
	return false;
}
#endif

auto to_upper(std::string_view in, const Locale_Type& loc) -> std::string
{
	auto out = std::string();
	to_upper(in, loc, out);
	return out;
}
auto to_title(std::string_view in, const Locale_Type& loc) -> std::string
{
	auto out = std::string();
	to_title(in, loc, out);
	return out;
}
auto to_lower(std::string_view in, const Locale_Type& loc) -> std::string
{
	auto out = std::string();
	to_lower(in, loc, out);
	return out;
}

#ifdef NUSPELL_USE_QT
auto to_upper(string_view in, const Locale_Type& loc, string& out) -> void
{
	const auto qs =
	    QString::fromUtf8(in.data(), static_cast<qsizetype>(in.size()));
	assign_qstring_utf8(to_upper_qstring(qs, loc), out);
}
auto to_title(string_view in, const Locale_Type& loc, string& out) -> void
{
	const auto qs =
	    QString::fromUtf8(in.data(), static_cast<qsizetype>(in.size()));
	std::u32string u32;
	qstring_to_u32(qs, u32);
	size_t first_cased = 0;
	while (first_cased < u32.size()) {
		const auto cp = u32[first_cased];
		if (QChar::isLower(cp) || QChar::isUpper(cp) ||
		    QChar::isTitleCase(cp))
			break;
		++first_cased;
	}
	if (first_cased == u32.size()) {
		assign_qstring_utf8(qs, out);
		return;
	}
	QString res;
	if (first_cased > 0) {
		res += QString::fromUcs4(u32.data(),
		                         static_cast<qsizetype>(first_cased));
	}
	res += titlecase_cp_qstring(u32[first_cased], loc);
	if (first_cased + 1 < u32.size()) {
		res += to_lower_qstring(
		    QString::fromUcs4(
		        u32.data() + first_cased + 1,
		        static_cast<qsizetype>(u32.size() - first_cased - 1)),
		    loc);
	}
	assign_qstring_utf8(res, out);
}
auto to_lower(u32string_view in, const Locale_Type& loc, u32string& out) -> void
{
	const auto qs =
	    QString::fromUcs4(in.data(), static_cast<qsizetype>(in.size()));
	qstring_to_u32(to_lower_qstring(qs, loc), out);
}
auto to_lower(string_view in, const Locale_Type& loc, string& out) -> void
{
	const auto qs =
	    QString::fromUtf8(in.data(), static_cast<qsizetype>(in.size()));
	assign_qstring_utf8(to_lower_qstring(qs, loc), out);
}

auto to_lower_char_at(std::string& s, size_t i, const Locale_Type& loc) -> void
{
	auto cp = valid_u8_next_cp(s, i);
	auto low = string();
	assign_qstring_utf8(
	    to_lower_qstring(QString::fromUcs4(&cp.cp, 1), loc), low);
	s.replace(i, cp.end_i - i, low);
}
auto to_title_char_at(std::string& s, size_t i, const Locale_Type& loc) -> void
{
	auto cp = valid_u8_next_cp(s, i);
	auto title = string();
	assign_qstring_utf8(titlecase_cp_qstring(cp.cp, loc), title);
	s.replace(i, cp.end_i - i, title);
}
#else
auto to_upper(string_view in, const Locale_Type& loc, string& out) -> void
{
	auto sp = icu::StringPiece(data(in), size(in));
	auto us = icu::UnicodeString::fromUTF8(sp);
	us.toUpper(loc);
	out.clear();
	us.toUTF8String(out);
}
auto to_title(string_view in, const Locale_Type& loc, string& out) -> void
{
	auto sp = icu::StringPiece(data(in), size(in));
	auto us = icu::UnicodeString::fromUTF8(sp);
	us.toTitle(nullptr, loc, U_TITLECASE_WHOLE_STRING);
	out.clear();
	us.toUTF8String(out);
}
auto to_lower(u32string_view in, const Locale_Type& loc, u32string& out) -> void
{
	auto us = utf32_to_icu(in);
	us.toLower(loc);
	icu_to_utf32(us, out);
}
auto to_lower(string_view in, const Locale_Type& loc, string& out) -> void
{
	auto sp = icu::StringPiece(data(in), size(in));
	auto us = icu::UnicodeString::fromUTF8(sp);
	us.toLower(loc);
	out.clear();
	us.toUTF8String(out);
}

auto to_lower_char_at(std::string& s, size_t i, const Locale_Type& loc) -> void
{
	auto cp = valid_u8_next_cp(s, i);
	auto us = icu::UnicodeString(UChar32(cp.cp));
	us.toLower(loc);
	auto u8_low = string();
	us.toUTF8String(u8_low);
	s.replace(i, cp.end_i - i, u8_low);
}
auto to_title_char_at(std::string& s, size_t i, const Locale_Type& loc) -> void
{
	auto cp = valid_u8_next_cp(s, i);
	auto us = icu::UnicodeString(UChar32(cp.cp));
	us.toTitle(nullptr, loc, U_TITLECASE_WHOLE_STRING);
	auto u8_title = string();
	us.toUTF8String(u8_title);
	s.replace(i, cp.end_i - i, u8_title);
}
#endif

/**
 * @internal
 * @brief Determines casing (capitalization) type for a word.
 *
 * Casing is sometimes referred to as capitalization.
 *
 * @param s word.
 * @return The casing type.
 */
auto classify_casing(string_view s) -> Casing
{
	size_t upper = 0;
	size_t lower = 0;
	for (size_t i = 0; i != size(s);) {
		char32_t c;
		valid_u8_advance_cp(s, i, c);
#ifdef NUSPELL_USE_QT
		if (QChar::isUpper(c))
			upper++;
		else if (QChar::isLower(c))
			lower++;
#else
		if (u_isupper(c))
			upper++;
		else if (u_islower(c))
			lower++;
#endif
		// else neutral
	}
	if (upper == 0)               // all lowercase, maybe with some neutral
		return Casing::SMALL; // most common case

	auto first_cp = valid_u8_next_cp(s, 0);
#ifdef NUSPELL_USE_QT
	auto first_capital = QChar::isUpper(first_cp.cp);
#else
	auto first_capital = u_isupper(first_cp.cp);
#endif
	if (first_capital && upper == 1)
		return Casing::INIT_CAPITAL; // second most common

	if (lower == 0)
		return Casing::ALL_CAPITAL;

	if (first_capital)
		return Casing::PASCAL;
	else
		return Casing::CAMEL;
}

/**
 * @internal
 * @brief Check if word[i] or word[i-1] are uppercase
 *
 * Check if the two chars are alphabetic and at least one of them is in
 * uppercase.
 *
 * @return true if at least one is uppercase, false otherwise.
 */
auto has_uppercase_at_compound_word_boundary(string_view word, size_t i) -> bool
{
	auto cp = valid_u8_next_cp(word, i);
	auto cp_prev = valid_u8_prev_cp(word, i);
#ifdef NUSPELL_USE_QT
	if (QChar::isUpper(cp.cp)) {
		if (QChar::isLetter(cp_prev.cp))
			return true;
	}
	else if (QChar::isUpper(cp_prev.cp) && QChar::isLetter(cp.cp))
		return true;
#else
	if (u_isupper(cp.cp)) {
		if (u_isalpha(cp_prev.cp))
			return true;
	}
	else if (u_isupper(cp_prev.cp) && u_isalpha(cp.cp))
		return true;
#endif
	return false;
}

#ifdef NUSPELL_USE_QT
Encoding_Converter::Encoding_Converter(const char* enc)
{
	auto normalized = normalize_encoding_name(enc);
	if (normalized.empty()) {
		mode = Mode::INVALID;
		return;
	}
	if (normalized == "UTF-8") {
		mode = Mode::UTF8;
		encoding_name = std::move(normalized);
		return;
	}
	if (QStringDecoder(normalized.c_str(), QStringConverter::Flag::Stateless)
	        .isValid()) {
		mode = Mode::QT_DECODER;
		encoding_name = std::move(normalized);
		return;
	}
	if (normalized == "ISO-8859-1") {
		mode = Mode::LATIN1;
		encoding_name = std::move(normalized);
		return;
	}
	if (normalized == "ISO-8859-15") {
		mode = Mode::ISO8859_15;
		encoding_name = std::move(normalized);
		return;
	}
	if (normalized == "WINDOWS-1252") {
		mode = Mode::CP1252;
		encoding_name = std::move(normalized);
		return;
	}
	mode = Mode::INVALID;
}

auto Encoding_Converter::to_utf8(string_view in, string& out) -> bool
{
	switch (mode) {
	case Mode::INVALID:
		out.clear();
		return false;
	case Mode::UTF8:
		if (validate_utf8(in)) {
			out.assign(in.data(), in.size());
			return true;
		}
		out.clear();
		return false;
	case Mode::QT_DECODER: {
		QStringDecoder decoder(encoding_name.c_str(),
		                       QStringConverter::Flag::Stateless);
		if (!decoder.isValid()) {
			out.clear();
			return false;
		}
		const QString decoded = decoder.decode(QByteArrayView(
		    in.data(), static_cast<qsizetype>(in.size())));
		if (decoder.hasError()) {
			out.clear();
			return false;
		}
		assign_qstring_utf8(decoded, out);
		return true;
	}
	case Mode::LATIN1:
		return decode_single_byte_to_utf8(
		    in, out,
		    [](unsigned char b) -> int32_t { return b; });
	case Mode::ISO8859_15:
		return decode_single_byte_to_utf8(
		    in, out, [](unsigned char b) -> int32_t {
			    return static_cast<int32_t>(
			        decode_iso8859_15_byte(b));
		    });
	case Mode::CP1252:
		return decode_single_byte_to_utf8(in, out, decode_cp1252_byte);
	}
	out.clear();
	return false;
}
#else
Encoding_Converter::Encoding_Converter(const char* enc)
{
	auto err = UErrorCode();
	cnv = ucnv_open(enc, &err);
}

Encoding_Converter::~Encoding_Converter()
{
	if (cnv)
		ucnv_close(cnv);
}

auto Encoding_Converter::to_utf8(string_view in, string& out) -> bool
{
	if (ucnv_getType(cnv) == UCNV_UTF8) {
		if (validate_utf8(in)) {
			out = in;
			return true;
		}
		else {
			out.clear();
			return false;
		}
	}
	auto err = U_ZERO_ERROR;
	auto len = ucnv_toAlgorithmic(UCNV_UTF8, cnv, out.data(), out.size(),
	                              in.data(), in.size(), &err);
	out.resize(len);
	if (err == U_BUFFER_OVERFLOW_ERROR) {
		err = U_ZERO_ERROR;
		ucnv_toAlgorithmic(UCNV_UTF8, cnv, out.data(), out.size(),
		                   in.data(), in.size(), &err);
	}
	return U_SUCCESS(err);
}
#endif

auto replace_ascii_char(string& s, char from, char to) -> void
{
	for (auto i = s.find(from); i != s.npos; i = s.find(from, i + 1)) {
		s[i] = to;
	}
}

auto erase_chars(string& s, string_view erase_chars) -> void
{
	if (erase_chars.empty())
		return;
	for (size_t i = 0, next_i = 0; i != size(s); i = next_i) {
		valid_u8_advance_index(s, next_i);
		auto enc_cp = string_view(&s[i], next_i - i);
		if (erase_chars.find(enc_cp) != erase_chars.npos) {
			s.erase(i, next_i - i);
			next_i = i;
		}
	}
	return;
}

/**
 * @internal
 * @brief Tests if word is a number.
 *
 * Allow numbers with dot ".", dash "-" or comma "," inbetween the digits, but
 * forbids double separators such as "..", "--" and ".,".
 */
auto is_number(string_view s) -> bool
{
	if (s.empty())
		return false;

	auto it = begin(s);
	if (s[0] == '-')
		++it;
	while (it != end(s)) {
		auto next = std::find_if(
		    it, end(s), [](auto c) { return c < '0' || c > '9'; });
		if (next == it)
			return false;
		if (next == end(s))
			return true;
		it = next;
		auto c = *it;
		if (c == '.' || c == ',' || c == '-')
			++it;
		else
			return false;
	}
	return false;
}

auto count_appereances_of(string_view haystack, string_view needles) -> size_t
{
	auto ret = size_t(0);
	for (size_t i = 0, next_i = 0; i != size(haystack); i = next_i) {
		valid_u8_advance_index(haystack, next_i);
		auto enc_cp = string_view(&haystack[i], next_i - i);
		ret += needles.find(enc_cp) != needles.npos;
	}
	return ret;
}

NUSPELL_END_INLINE_NAMESPACE
} // namespace nuspell
