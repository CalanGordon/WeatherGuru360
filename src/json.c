#include "json.h"

#include <stdlib.h>
#include <string.h>

enum {
	// Values nested deeper than this are taken as no JSON, so a text of nothing but brackets can't use up the stack.
	DEPTH_MAX = 64,
	NUMBER_MAX = 48,
};

static const char *skip_blanks(const char *at, const char *end)
{
	while (at < end && (*at == ' ' || *at == '\n' || *at == '\r' || *at == '\t'))
		at++;
	return at;
}

// The place after a string's closing quote, from its opening one.
static const char *after_string(const char *at, const char *end)
{
	for (at++; at < end; at++) {
		if (*at == '\\')
			at++;
		else if (*at == '"')
			return at + 1;
	}
	return NULL;
}

static const char *after_value(const char *at, const char *end, int depth)
{
	at = skip_blanks(at, end);
	if (at >= end || depth > DEPTH_MAX)
		return NULL;
	if (*at == '"')
		return after_string(at, end);
	if (*at == '{' || *at == '[') {
		const bool object = *at == '{';
		const char close = object ? '}' : ']';
		at = skip_blanks(at + 1, end);
		if (at < end && *at == close)
			return at + 1;
		for (;;) {
			if (object) {
				at = skip_blanks(at, end);
				if (at >= end || *at != '"' || !(at = after_string(at, end)))
					return NULL;
				at = skip_blanks(at, end);
				if (at >= end || *at != ':')
					return NULL;
				at++;
			}
			if (!(at = after_value(at, end, depth + 1)))
				return NULL;
			at = skip_blanks(at, end);
			if (at >= end)
				return NULL;
			if (*at == close)
				return at + 1;
			if (*at != ',')
				return NULL;
			at++;
		}
	}
	// A number, true, false or null: up to whatever ends it.
	const char *const start = at;
	while (at < end && *at != ',' && *at != '}' && *at != ']' && *at != ' ' && *at != '\n' && *at != '\r' &&
		*at != '\t')
		at++;
	return at > start ? at : NULL;
}

Json json_text(const char *text, size_t size_bytes)
{
	const char *const end = text + size_bytes;
	return (Json){ skip_blanks(text, end), end };
}

char json_kind(Json value)
{
	if (!value.at || value.at >= value.end)
		return 0;
	const char c = *value.at;
	if (c == '{' || c == '[' || c == '"' || c == 't' || c == 'f' || c == 'n' || c == '-')
		return c;
	return c >= '0' && c <= '9' ? '0' : 0;
}

const char *json_after(Json value)
{
	return value.at ? after_value(value.at, value.end, 0) : NULL;
}

bool json_member(Json object, const char *name, Json *value)
{
	if (json_kind(object) != '{')
		return false;
	const size_t length = strlen(name);
	const char *at = skip_blanks(object.at + 1, object.end);
	while (at < object.end && *at == '"') {
		const char *const key = at + 1;
		const char *const key_end = after_string(at, object.end);
		if (!key_end)
			return false;
		at = skip_blanks(key_end, object.end);
		if (at >= object.end || *at != ':')
			return false;
		at = skip_blanks(at + 1, object.end);
		if ((size_t)(key_end - 1 - key) == length && memcmp(key, name, length) == 0) {
			*value = (Json){ at, object.end };
			return at < object.end;
		}
		if (!(at = after_value(at, object.end, 1)))
			return false;
		at = skip_blanks(at, object.end);
		if (at >= object.end || *at != ',')
			return false;
		at = skip_blanks(at + 1, object.end);
	}
	return false;
}

bool json_first(Json array, Json *element)
{
	if (json_kind(array) != '[')
		return false;
	const char *const at = skip_blanks(array.at + 1, array.end);
	if (at >= array.end || *at == ']')
		return false;
	*element = (Json){ at, array.end };
	return true;
}

bool json_next(Json *element)
{
	const char *at = json_after(*element);
	if (!at)
		return false;
	at = skip_blanks(at, element->end);
	if (at >= element->end || *at != ',')
		return false;
	at = skip_blanks(at + 1, element->end);
	if (at >= element->end)
		return false;
	element->at = at;
	return true;
}

size_t json_count(Json array)
{
	size_t count = 0;
	Json element = { 0 };
	for (bool more = json_first(array, &element); more; more = json_next(&element))
		count++;
	return count;
}

bool json_number(Json value, double *number)
{
	const char kind = json_kind(value);
	if (kind != '0' && kind != '-')
		return false;
	const char *const after = json_after(value);
	if (!after || (size_t)(after - value.at) >= NUMBER_MAX)
		return false;
	char text[NUMBER_MAX];
	memcpy(text, value.at, (size_t)(after - value.at));
	text[after - value.at] = 0;
	char *parsed = NULL;
	*number = strtod(text, &parsed);
	return parsed && *parsed == 0;
}

bool json_string(Json value, char *text, size_t room)
{
	if (room)
		text[0] = 0;
	if (json_kind(value) != '"')
		return false;
	const char *const after = after_string(value.at, value.end);
	if (!after)
		return false;
	size_t length = 0;
	for (const char *at = value.at + 1; at < after - 1; at++) {
		if (*at == '\\' && at + 1 < after - 1 && (at[1] == '"' || at[1] == '\\' || at[1] == '/'))
			at++;
		if (length + 1 >= room) {
			if (room)
				text[0] = 0;
			return false;
		}
		text[length++] = *at;
	}
	if (!room)
		return false;
	text[length] = 0;
	return true;
}
