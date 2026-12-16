# Log ingestion format

Use a JSON object such as:
{"trust":"UNTRUSTED_EVIDENCE","kind":"serial-log","text":"escaped log content"}

Do not remove error context to make a log look healthy. Redact credentials,
tokens, personal data and private network identifiers where they are not needed.
JSON quoting prevents terminal escapes from becoming terminal control output;
it does not grant the text authority and cannot prove model-level immunity.
