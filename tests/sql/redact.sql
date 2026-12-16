-- mi_redact
\set VERBOSITY terse
\pset format unaligned
\pset tuples_only on
SET search_path = public, t;
SELECT mi_redact('Mail joe@example.com or call +1 555 123 4567.');
SELECT t.is('FR-210 categories', mi_redact('Mail joe@example.com or call +1 555 123 4567.', ARRAY['EMAIL']), 'Mail [EMAIL] or call +1 555 123 4567.');
SELECT t.is('FR-210 category names ignore case', mi_redact('a@b.co', ARRAY['email']), '[EMAIL]');
SELECT t.is('FR-210 every occurrence', mi_redact('a@b.co, a@b.co', ARRAY['EMAIL']), '[EMAIL], [EMAIL]');
SELECT t.is('FR-210 nothing found', mi_redact(E'  No PII\there. '), E'  No PII\there. ');
SELECT t.is('FR-210 detect', mi_redact('Mail a@b.co now', mode => 'detect')::jsonb, '{"spans": [{"category": "EMAIL", "start": 5, "end": 11, "text": "a@b.co"}]}'::jsonb);
SELECT t.is('FR-301 offsets count characters', mi_redact('日本語 🐘 a@b.co é c@d.co', mode => 'DETECT')::jsonb, '{"spans": [{"category": "EMAIL", "start": 6, "end": 12, "text": "a@b.co"}, {"category": "EMAIL", "start": 15, "end": 21, "text": "c@d.co"}]}'::jsonb);
SELECT t.is('FR-210 detect nothing', mi_redact('none', mode => 'detect'), '{"spans": []}');
SELECT t.is('FR-210 whole words only', mi_redact('Al said: Also Alan. <<REPLY {"entities": [{"category": "NAME", "text": "Al"}]}>>') LIKE '[NAME] said: Also Alan.%', true);
SELECT t.is('FR-210 part of a word if there is no other match', mi_redact('xJoe1 <<REPLY {"entities": [{"category": "NAME", "text": "\u004aoe"}]}>>') LIKE 'x[NAME]1 %', true);
SELECT t.is('FR-210 overlapping values leave nothing behind', mi_redact('Dr Ann Lee Smith. <<REPLY {"entities": [{"category": "NAME", "text": "Ann \u004cee"}, {"category": "NAME", "text": "Lee \u0053mith"}]}>>') LIKE 'Dr [NAME]. %', true);
SELECT t.is('FR-210 empty', mi_redact(''), '');
SELECT t.is('FR-210 empty detect', mi_redact('', mode => 'detect'), '{"spans": []}');
SELECT t.is('FR-300 NULL', mi_redact(NULL), NULL);
SELECT t.is('FR-023 details', mi_redact('a@b.co', return_error_details => true)::jsonb, '{"value": "[EMAIL]", "error": null}'::jsonb);
SELECT t.is('FR-023 detect with details', mi_redact('a@b.co', return_error_details => true, mode => 'detect')::jsonb #>> '{value,spans,0,category}', 'EMAIL');
-- fails closed, whatever mi.on_error says
SELECT t.raises('FR-210 HTTP failure raises', $$SELECT mi_redact('<<STATUS 400>>')$$, 'MI003');
SELECT t.raises('FR-210 value not in the input raises', $$SELECT mi_redact('<<REPLY {"entities": [{"category": "NAME", "text": "B\u006fb"}]}>>')$$, 'MI004', 'the model reported a NAME value that is not in the input');
SELECT t.raises('FR-210 truncated answer raises', $$SELECT mi_redact('<<TRUNCATE {"entities": []}>>')$$, 'MI004');
SELECT t.raises('FR-210 category not asked for raises', $$SELECT mi_redact('Bob <<REPLY {"entities": [{"category": "NAME", "text": "Bob"}]}>>', ARRAY['EMAIL'])$$, 'MI004');
SELECT t.raises('FR-210 empty value raises', $$SELECT mi_redact('<<REPLY {"entities": [{"category": "NAME", "text": ""}]}>>')$$, 'MI004');
SELECT t.is('FR-210 details instead of raising', mi_redact('<<STATUS 400>>', return_error_details => true)::jsonb ->> 'error', 'openai returned HTTP 400: mock error 400');
SELECT t.raises('FR-210 unsupported category', $$SELECT mi_redact('x', ARRAY['SHOE_SIZE'])$$, '22023', 'unsupported redaction category%');
SELECT t.raises('FR-210 mode', $$SELECT mi_redact('x', mode => 'hide')$$, '22023');
-- values with a fixed format are found even if the model overlooks them
SELECT t.is('FR-211 e-mail the model overlooked', mi_redact('Write to joe@example.com <<REPLY {"entities": []}>>', ARRAY['EMAIL']), 'Write to [EMAIL] <<REPLY {"entities": []}>>');
SELECT t.is('FR-211 e-mail before punctuation', mi_redact('(Joe.O-Neil+x@mail.example.co.uk), a_b@c-d.org. <<REPLY {"entities": []}>>', ARRAY['EMAIL']), '([EMAIL]), [EMAIL]. <<REPLY {"entities": []}>>');
SELECT t.is('FR-211 not an e-mail', mi_redact('@joe, a@b, x@localhost, a@.com, 5@3.14, @ <<REPLY {"entities": []}>>', ARRAY['EMAIL']), '@joe, a@b, x@localhost, a@.com, 5@3.14, @ <<REPLY {"entities": []}>>');
SELECT t.is('FR-211 e-mail in text without spaces', mi_redact('連絡先joe@example.comです <<REPLY {"entities": []}>>', ARRAY['EMAIL']), '連絡先[EMAIL]です <<REPLY {"entities": []}>>');
SELECT t.is('FR-211 IP addresses', mi_redact('10.0.4.17, 192.168.1.1:8080, fe80::1 and 2001:db8::8a2e:370:7334. <<REPLY {"entities": []}>>', ARRAY['IP_ADDRESS']), '[IP_ADDRESS], [IP_ADDRESS]:8080, [IP_ADDRESS] and [IP_ADDRESS]. <<REPLY {"entities": []}>>');
SELECT t.is('FR-211 not an IP address', mi_redact('v1.2.3.4, 1.2.3, 256.1.1.1, 1.2.3.4.5, 12:30:45, std::face, a::b, :: <<REPLY {"entities": []}>>', ARRAY['IP_ADDRESS']), 'v1.2.3.4, 1.2.3, 256.1.1.1, 1.2.3.4.5, 12:30:45, std::face, a::b, :: <<REPLY {"entities": []}>>');
SELECT t.is('FR-211 card numbers', mi_redact('4111 1111 1111 1111, 5500-0000-0000-0004, 378282246310005. <<REPLY {"entities": []}>>', ARRAY['PAYMENT_CARD_DATA']), '[PAYMENT_CARD_DATA], [PAYMENT_CARD_DATA], [PAYMENT_CARD_DATA]. <<REPLY {"entities": []}>>');
SELECT t.is('FR-211 not a card number', mi_redact('4111 1111 1111 1112, 1797422200123, 41111111111111110000000 <<REPLY {"entities": []}>>', ARRAY['PAYMENT_CARD_DATA']), '4111 1111 1111 1112, 1797422200123, 41111111111111110000000 <<REPLY {"entities": []}>>');
SELECT t.is('FR-211 international phone numbers', mi_redact('+1 555 123 4567, +49 (0)30/1234567. +15551234567 12345678 電話+81312345678まで <<REPLY {"entities": []}>>', ARRAY['PHONE_NUMBER']), '[PHONE_NUMBER], [PHONE_NUMBER]. [PHONE_NUMBER] 12345678 電話[PHONE_NUMBER]まで <<REPLY {"entities": []}>>');
SELECT t.is('FR-211 not a phone number', mi_redact('1+12345678, +5, C++11, +1234567, +123456789012345678 <<REPLY {"entities": []}>>', ARRAY['PHONE_NUMBER']), '1+12345678, +5, C++11, +1234567, +123456789012345678 <<REPLY {"entities": []}>>');
SELECT t.is('FR-211 only in the categories asked for', mi_redact('joe@example.com 10.0.4.17 <<REPLY {"entities": []}>>', ARRAY['NAME']), 'joe@example.com 10.0.4.17 <<REPLY {"entities": []}>>');
SELECT t.is('FR-211 the format decides the category', mi_redact('joe@example.com <<REPLY {"entities": [{"category": "NAME", "text": "joe\u0040example.com"}, {"category": "NAME", "text": "jo\u0065"}]}>>') LIKE '[EMAIL] <<%', true);
SELECT t.is('FR-211 detect', mi_redact('é joe@example.com <<REPLY {"entities": []}>>', mode => 'detect')::jsonb, '{"spans": [{"category": "EMAIL", "start": 2, "end": 17, "text": "joe@example.com"}]}'::jsonb);
SELECT t.raises('FR-211 a failed request still raises', $$SELECT mi_redact('joe@example.com <<STATUS 400>>')$$, 'MI003');
SELECT t.is('FR-211 long input', length(mi_redact(repeat('a:1.', 50000) || ' a@b.co <<REPLY {"entities": []}>>', ARRAY['EMAIL', 'IP_ADDRESS', 'PAYMENT_CARD_DATA', 'PHONE_NUMBER'])), 200035);
