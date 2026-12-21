// SPDX-License-Identifier: GPL-3.0-only
//! The small XML property-list subset the usbmuxd protocol actually uses.
//!
//! usbmuxd's "plist protocol" (header version 1, message type 8) carries an
//! XML property list in every request and reply. Only five value kinds ever
//! appear in the messages this client sends or reads: dictionaries, arrays,
//! strings, integers and booleans, plus base64 `<data>` for a pairing record.
//! Hand-writing that subset keeps the dependency list of a transport that
//! runs before any authentication to `serde`/`serde_json` alone.

use std::collections::BTreeMap;
use std::fmt::Write as _;

#[derive(Debug, Clone, PartialEq)]
pub enum Plist {
    Dict(BTreeMap<String, Plist>),
    Array(Vec<Plist>),
    String(String),
    Integer(i64),
    Boolean(bool),
    Data(Vec<u8>),
}

impl Plist {
    pub fn dict(entries: impl IntoIterator<Item = (&'static str, Plist)>) -> Self {
        Self::Dict(
            entries
                .into_iter()
                .map(|(key, value)| (key.to_owned(), value))
                .collect(),
        )
    }

    pub fn string(value: impl Into<String>) -> Self {
        Self::String(value.into())
    }

    pub fn get(&self, key: &str) -> Option<&Plist> {
        match self {
            Self::Dict(entries) => entries.get(key),
            _ => None,
        }
    }

    pub fn as_str(&self) -> Option<&str> {
        match self {
            Self::String(value) => Some(value.as_str()),
            _ => None,
        }
    }

    pub fn as_i64(&self) -> Option<i64> {
        match self {
            Self::Integer(value) => Some(*value),
            _ => None,
        }
    }

    pub fn as_array(&self) -> Option<&[Plist]> {
        match self {
            Self::Array(values) => Some(values.as_slice()),
            _ => None,
        }
    }

    pub fn as_data(&self) -> Option<&[u8]> {
        match self {
            Self::Data(bytes) => Some(bytes.as_slice()),
            _ => None,
        }
    }

    /// Serialises to the exact document shape usbmuxd and `libusbmuxd` both
    /// accept: the standard PropertyList-1.0 DTD declaration, `plist` version
    /// 1.0, one root value.
    pub fn to_xml(&self) -> String {
        let mut text = String::from(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n\
             <!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \
             \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n\
             <plist version=\"1.0\">\n",
        );
        self.write_value(&mut text, 1);
        text.push_str("</plist>\n");
        text
    }

    fn write_value(&self, out: &mut String, depth: usize) {
        let pad = "\t".repeat(depth);
        match self {
            Self::Dict(entries) => {
                let _ = writeln!(out, "{pad}<dict>");
                for (key, value) in entries {
                    let _ = writeln!(out, "{pad}\t<key>{}</key>", escape(key));
                    value.write_value(out, depth + 1);
                }
                let _ = writeln!(out, "{pad}</dict>");
            }
            Self::Array(values) => {
                let _ = writeln!(out, "{pad}<array>");
                for value in values {
                    value.write_value(out, depth + 1);
                }
                let _ = writeln!(out, "{pad}</array>");
            }
            Self::String(value) => {
                let _ = writeln!(out, "{pad}<string>{}</string>", escape(value));
            }
            Self::Integer(value) => {
                let _ = writeln!(out, "{pad}<integer>{value}</integer>");
            }
            Self::Boolean(value) => {
                let _ = writeln!(out, "{pad}<{}/>", if *value { "true" } else { "false" });
            }
            Self::Data(bytes) => {
                let _ = writeln!(out, "{pad}<data>{}</data>", base64(bytes));
            }
        }
    }
}

fn escape(value: &str) -> String {
    let mut out = String::with_capacity(value.len());
    for character in value.chars() {
        match character {
            '&' => out.push_str("&amp;"),
            '<' => out.push_str("&lt;"),
            '>' => out.push_str("&gt;"),
            other => out.push(other),
        }
    }
    out
}

fn unescape(value: &str) -> String {
    // The five XML predefined entities plus the numeric forms a property-list
    // writer may emit. Anything else stays literal rather than silently
    // dropping a byte of a serial number or a pairing record.
    let mut out = String::with_capacity(value.len());
    let mut rest = value;
    while let Some(start) = rest.find('&') {
        out.push_str(&rest[..start]);
        rest = &rest[start..];
        let Some(end) = rest.find(';') else {
            break;
        };
        let entity = &rest[1..end];
        match entity {
            "amp" => out.push('&'),
            "lt" => out.push('<'),
            "gt" => out.push('>'),
            "quot" => out.push('"'),
            "apos" => out.push('\''),
            numeric if numeric.starts_with("#x") || numeric.starts_with("#X") => {
                match u32::from_str_radix(&numeric[2..], 16).ok().and_then(char::from_u32) {
                    Some(character) => out.push(character),
                    None => out.push_str(&rest[..=end]),
                }
            }
            numeric if numeric.starts_with('#') => {
                match numeric[1..].parse::<u32>().ok().and_then(char::from_u32) {
                    Some(character) => out.push(character),
                    None => out.push_str(&rest[..=end]),
                }
            }
            _ => out.push_str(&rest[..=end]),
        }
        rest = &rest[end + 1..];
    }
    out.push_str(rest);
    out
}

const BASE64_ALPHABET: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

fn base64(bytes: &[u8]) -> String {
    let mut out = String::with_capacity(bytes.len().div_ceil(3) * 4);
    for group in bytes.chunks(3) {
        let mut packed = [0u8; 3];
        packed[..group.len()].copy_from_slice(group);
        let value = (u32::from(packed[0]) << 16) | (u32::from(packed[1]) << 8) | u32::from(packed[2]);
        let digits = [
            BASE64_ALPHABET[(value >> 18) as usize & 63],
            BASE64_ALPHABET[(value >> 12) as usize & 63],
            BASE64_ALPHABET[(value >> 6) as usize & 63],
            BASE64_ALPHABET[value as usize & 63],
        ];
        out.push(digits[0] as char);
        out.push(digits[1] as char);
        out.push(if group.len() > 1 { digits[2] as char } else { '=' });
        out.push(if group.len() > 2 { digits[3] as char } else { '=' });
    }
    out
}

fn unbase64(text: &str) -> Option<Vec<u8>> {
    let mut out = Vec::new();
    let mut accumulator: u32 = 0;
    let mut bits = 0u32;
    for character in text.bytes() {
        if character.is_ascii_whitespace() || character == b'=' {
            continue;
        }
        let digit = BASE64_ALPHABET.iter().position(|value| *value == character)? as u32;
        accumulator = (accumulator << 6) | digit;
        bits += 6;
        if bits >= 8 {
            bits -= 8;
            out.push((accumulator >> bits) as u8);
        }
    }
    Some(out)
}

/// A single-pass reader for the documents usbmuxd replies with. Unknown
/// elements are a hard error: a transport that classifies failure modes for
/// the user must never silently read a reply it did not understand.
pub fn parse(text: &str) -> Result<Plist, String> {
    let mut reader = Reader {
        text: text.as_bytes(),
        position: 0,
    };
    reader.skip_prologue()?;
    let value = reader.value()?;
    Ok(value)
}

struct Reader<'a> {
    text: &'a [u8],
    position: usize,
}

impl<'a> Reader<'a> {
    fn skip_whitespace(&mut self) {
        while self.position < self.text.len() && self.text[self.position].is_ascii_whitespace() {
            self.position += 1;
        }
    }

    fn skip_prologue(&mut self) -> Result<(), String> {
        loop {
            self.skip_whitespace();
            if self.text[self.position..].starts_with(b"<?") {
                self.consume_until(b"?>")?;
            } else if self.text[self.position..].starts_with(b"<!") {
                self.consume_until(b">")?;
            } else if self.text[self.position..].starts_with(b"<plist") {
                self.consume_until(b">")?;
            } else {
                return Ok(());
            }
        }
    }

    fn consume_until(&mut self, terminator: &[u8]) -> Result<(), String> {
        let rest = &self.text[self.position..];
        let offset = find(rest, terminator).ok_or("unterminated property-list markup")?;
        self.position += offset + terminator.len();
        Ok(())
    }

    fn open_tag(&mut self) -> Result<(String, bool), String> {
        self.skip_whitespace();
        if self.position >= self.text.len() || self.text[self.position] != b'<' {
            return Err("expected a property-list element".into());
        }
        let rest = &self.text[self.position..];
        let end = find(rest, b">").ok_or("unterminated property-list element")?;
        let raw = std::str::from_utf8(&rest[1..end]).map_err(|_| "property-list is not UTF-8")?;
        self.position += end + 1;
        let empty = raw.ends_with('/');
        let name = raw.trim_end_matches('/').split_whitespace().next().unwrap_or("").to_owned();
        Ok((name, empty))
    }

    fn text_until_close(&mut self, name: &str) -> Result<String, String> {
        let closing = format!("</{name}>");
        let rest = &self.text[self.position..];
        let end = find(rest, closing.as_bytes())
            .ok_or_else(|| format!("unterminated <{name}> in the property list"))?;
        let raw = std::str::from_utf8(&rest[..end]).map_err(|_| "property-list is not UTF-8")?;
        self.position += end + closing.len();
        Ok(raw.to_owned())
    }

    fn expect_close(&mut self, name: &str) -> Result<(), String> {
        self.skip_whitespace();
        let closing = format!("</{name}>");
        if !self.text[self.position..].starts_with(closing.as_bytes()) {
            return Err(format!("expected </{name}> in the property list"));
        }
        self.position += closing.len();
        Ok(())
    }

    fn peek_close(&mut self, name: &str) -> bool {
        self.skip_whitespace();
        self.text[self.position..].starts_with(format!("</{name}>").as_bytes())
    }

    fn value(&mut self) -> Result<Plist, String> {
        let (name, empty) = self.open_tag()?;
        match (name.as_str(), empty) {
            ("true", _) => Ok(Plist::Boolean(true)),
            ("false", _) => Ok(Plist::Boolean(false)),
            ("dict", true) | ("array", true) if empty => Ok(if name == "dict" {
                Plist::Dict(BTreeMap::new())
            } else {
                Plist::Array(Vec::new())
            }),
            ("string", true) => Ok(Plist::String(String::new())),
            ("data", true) => Ok(Plist::Data(Vec::new())),
            ("string", false) => Ok(Plist::String(unescape(&self.text_until_close("string")?))),
            ("integer", false) => {
                let raw = self.text_until_close("integer")?;
                raw.trim()
                    .parse::<i64>()
                    .map(Plist::Integer)
                    .map_err(|_| format!("invalid property-list integer: {raw}"))
            }
            ("real", false) => {
                // usbmuxd never sends one, but a reply that carries it must be
                // reported as unsupported rather than mis-read as an integer.
                let _ = self.text_until_close("real")?;
                Err("unsupported <real> value in a usbmuxd reply".into())
            }
            ("data", false) => {
                let raw = self.text_until_close("data")?;
                unbase64(&raw).map(Plist::Data).ok_or_else(|| "invalid base64 <data>".into())
            }
            ("dict", false) => {
                let mut entries = BTreeMap::new();
                while !self.peek_close("dict") {
                    let (key_tag, key_empty) = self.open_tag()?;
                    if key_tag != "key" {
                        return Err(format!("expected <key>, found <{key_tag}>"));
                    }
                    let key = if key_empty {
                        String::new()
                    } else {
                        unescape(&self.text_until_close("key")?)
                    };
                    entries.insert(key, self.value()?);
                }
                self.expect_close("dict")?;
                Ok(Plist::Dict(entries))
            }
            ("array", false) => {
                let mut values = Vec::new();
                while !self.peek_close("array") {
                    values.push(self.value()?);
                }
                self.expect_close("array")?;
                Ok(Plist::Array(values))
            }
            (other, _) => Err(format!("unsupported property-list element <{other}>")),
        }
    }
}

fn find(haystack: &[u8], needle: &[u8]) -> Option<usize> {
    haystack
        .windows(needle.len())
        .position(|window| window == needle)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_connect_request_round_trips_through_the_xml_writer_and_reader() {
        let request = Plist::dict([
            ("MessageType", Plist::string("Connect")),
            ("DeviceID", Plist::Integer(7)),
            ("PortNumber", Plist::Integer(0x9f1f)),
        ]);
        let parsed = parse(&request.to_xml()).unwrap();
        assert_eq!(parsed, request);
    }

    #[test]
    fn the_document_declares_the_property_list_doctype_usbmuxd_expects() {
        let xml = Plist::dict([("MessageType", Plist::string("Listen"))]).to_xml();
        assert!(xml.starts_with("<?xml version=\"1.0\" encoding=\"UTF-8\"?>"));
        assert!(xml.contains("-//Apple//DTD PLIST 1.0//EN"));
        assert!(xml.contains("<plist version=\"1.0\">"));
    }

    #[test]
    fn a_device_list_reply_reads_back_as_nested_dictionaries() {
        let reply = r#"<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>DeviceList</key>
	<array>
		<dict>
			<key>DeviceID</key><integer>4</integer>
			<key>MessageType</key><string>Attached</string>
			<key>Properties</key>
			<dict>
				<key>ConnectionType</key><string>USB</string>
				<key>SerialNumber</key><string>00008110-000A1B2C3D4E5F6G</string>
			</dict>
		</dict>
	</array>
</dict>
</plist>
"#;
        let parsed = parse(reply).unwrap();
        let devices = parsed.get("DeviceList").unwrap().as_array().unwrap();
        assert_eq!(devices.len(), 1);
        assert_eq!(devices[0].get("DeviceID").unwrap().as_i64(), Some(4));
        let properties = devices[0].get("Properties").unwrap();
        assert_eq!(properties.get("ConnectionType").unwrap().as_str(), Some("USB"));
        assert_eq!(
            properties.get("SerialNumber").unwrap().as_str(),
            Some("00008110-000A1B2C3D4E5F6G")
        );
    }

    #[test]
    fn booleans_and_empty_elements_read_without_a_body() {
        let parsed = parse(
            "<plist version=\"1.0\"><dict><key>EscrowBag</key><data/><key>Paired</key><true/>\
             <key>Empty</key><string/></dict></plist>",
        )
        .unwrap();
        assert_eq!(parsed.get("EscrowBag").unwrap().as_data(), Some(&[][..]));
        assert_eq!(parsed.get("Paired"), Some(&Plist::Boolean(true)));
        assert_eq!(parsed.get("Empty").unwrap().as_str(), Some(""));
    }

    #[test]
    fn base64_data_round_trips_including_the_unpadded_tail_lengths() {
        for length in 0..32usize {
            let bytes: Vec<u8> = (0..length).map(|index| (index * 7 + 3) as u8).collect();
            let document = Plist::Dict(
                [("PairRecordData".to_owned(), Plist::Data(bytes.clone()))]
                    .into_iter()
                    .collect(),
            );
            let parsed = parse(&document.to_xml()).unwrap();
            assert_eq!(
                parsed.get("PairRecordData").unwrap().as_data(),
                Some(bytes.as_slice()),
                "length {length}"
            );
        }
    }

    #[test]
    fn markup_characters_in_a_device_name_survive_escaping() {
        let name = "Score & <Host> \"link\"";
        let document = Plist::Dict(
            [("ProgName".to_owned(), Plist::string(name))]
                .into_iter()
                .collect(),
        );
        let xml = document.to_xml();
        assert!(!xml.contains("& <"), "raw markup must be escaped: {xml}");
        assert_eq!(
            parse(&xml).unwrap().get("ProgName").unwrap().as_str(),
            Some("Score & <Host> \"link\"")
        );
    }

    #[test]
    fn an_unknown_element_is_an_error_rather_than_a_silent_empty_reply() {
        let error = parse("<plist version=\"1.0\"><date>2026-12-21T00:00:00Z</date></plist>")
            .unwrap_err();
        assert!(error.contains("<date>"), "{error}");
    }

    #[test]
    fn a_truncated_reply_is_an_error_rather_than_a_partial_dictionary() {
        assert!(parse("<plist version=\"1.0\"><dict><key>MessageType</key>").is_err());
    }
}
