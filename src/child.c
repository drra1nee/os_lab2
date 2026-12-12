#include "common.h"

/* проверка латинских гласных букв */
static int is_ascii_vowel(char c) {
    switch (c) {
        case 'a': case 'e': case 'i': case 'o': case 'u': case 'y':
        case 'A': case 'E': case 'I': case 'O': case 'U': case 'Y':
            return 1;
        default:
            return 0;
    }
}

/* определение ожидаемой длины символа UTF-8 по первому байту */
static int utf8_char_len(unsigned char b) {
    if (b < 0x80) return 1;
    if ((b & 0xE0) == 0xC0) return 2;
    if ((b & 0xF0) == 0xE0) return 3;
    if ((b & 0xF8) == 0xF0) return 4;
    return 1;
}

/* проверка символа UTF-8 заданной длины на гласную букву */
static int is_utf8_vowel(const unsigned char *s, int len) {
    if (len == 1) {
        return is_ascii_vowel((char)s[0]);
    }

    if (len == 2) {
        /* русские гласные в 2-байтовой кодировке UTF-8 */
        if (s[0] == 0xD0) {
            unsigned char c = s[1];
            if (c == 0x90 || c == 0xB0 ||  /* А, а */
                c == 0x95 || c == 0xB5 ||  /* Е, е */
                c == 0x81 ||               /* Ё */
                c == 0x98 || c == 0xB8 ||  /* И, и */
                c == 0x9E || c == 0xBE ||  /* О, о */
                c == 0xA3 ||               /* У */
                c == 0xAB ||               /* Ы */
                c == 0xAD ||               /* Э */
                c == 0xAE ||               /* Ю */
                c == 0xAF) {               /* Я */
                return 1;
            }
        } else if (s[0] == 0xD1) {
            unsigned char c = s[1];
            if (c == 0x91 ||  /* ё */
                c == 0x83 ||  /* у */
                c == 0x8B ||  /* ы */
                c == 0x8D ||  /* э */
                c == 0x8E ||  /* ю */
                c == 0x8F) {  /* я */
                return 1;
            }
        }
    }

    return 0;
}

/* сброс выходного буфера в стандартный вывод */
static BOOL flush_output(HANDLE hStdOut, char *out_buf, DWORD *out_pos) {
    if (*out_pos > 0) {
        if (!write_all(hStdOut, out_buf, *out_pos)) {
            print_error("WriteFile failed");
            return FALSE;
        }
        *out_pos = 0;
    }
    return TRUE;
}

/* добавление байтов в выходной буфер со сбросом при заполнении (без выхода за буфер) */
static BOOL append_output(HANDLE hStdOut, char *out_buf, DWORD *out_pos,
                          const unsigned char *data, int len) {
    if (*out_pos + (DWORD)len > BUFFER_SIZE) {
        if (!flush_output(hStdOut, out_buf, out_pos)) {
            return FALSE;
        }
    }
    memcpy(out_buf + *out_pos, data, (size_t)len);
    *out_pos += (DWORD)len;
    return TRUE;
}

/* обработка одного завершенного UTF-8 символа в потоковом режиме */
static BOOL process_char(HANDLE hStdOut, char *out_buf, DWORD *out_pos,
                         const unsigned char *seq, int len,
                         BOOL *has_unterminated_line) {
    if (len == 1 && seq[0] == '\r') {
        return TRUE;
    }

    if (len == 1 && seq[0] == '\n') {
        if (!append_output(hStdOut, out_buf, out_pos, seq, 1)) {
            return FALSE;
        }
        if (!flush_output(hStdOut, out_buf, out_pos)) {
            return FALSE;
        }
        *has_unterminated_line = FALSE;
        return TRUE;
    }

    *has_unterminated_line = TRUE;
    if (is_utf8_vowel(seq, len)) {
        return TRUE; /* пропускаем гласную букву */
    }

    return append_output(hStdOut, out_buf, out_pos, seq, len);
}

int main(void) {
    log_pid("CHILD", "Started, reading from pipe...");

    /* стандартные потоки были перенаправлены родителем: stdin из pipe, stdout в файл */
    HANDLE hStdIn = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE hStdOut = GetStdHandle(STD_OUTPUT_HANDLE);

    if (hStdIn == INVALID_HANDLE_VALUE || hStdIn == NULL ||
        hStdOut == INVALID_HANDLE_VALUE || hStdOut == NULL) {
        print_error("Failed to get standard handles");
        return 1;
    }

    unsigned char in_buf[BUFFER_SIZE];
    char out_buf[BUFFER_SIZE];
    DWORD out_pos = 0;
    unsigned char pending[4];
    int pending_len = 0;
    int expected_len = 0;
    BOOL has_unterminated_line = FALSE;
    DWORD bytes_read = 0;

    /* потоковое чтение байтов из stdin (канала) до EOF без ограничения длины строки */
    while (ReadFile(hStdIn, in_buf, sizeof(in_buf), &bytes_read, NULL) && bytes_read > 0) {
        for (DWORD i = 0; i < bytes_read; ++i) {
            unsigned char b = in_buf[i];

            if (pending_len > 0) {
                if ((b & 0xC0) == 0x80) {
                    pending[pending_len++] = b;
                    if (pending_len == expected_len) {
                        if (!process_char(hStdOut, out_buf, &out_pos,
                                          pending, pending_len, &has_unterminated_line)) {
                            return 1;
                        }
                        pending_len = 0;
                        expected_len = 0;
                    }
                    continue;
                } else {
                    /* незавершенная UTF-8 последовательность: выводим как есть */
                    if (!append_output(hStdOut, out_buf, &out_pos, pending, pending_len)) {
                        return 1;
                    }
                    has_unterminated_line = TRUE;
                    pending_len = 0;
                    expected_len = 0;
                }
            }

            expected_len = utf8_char_len(b);
            if (expected_len == 1) {
                if (!process_char(hStdOut, out_buf, &out_pos,
                                  &b, 1, &has_unterminated_line)) {
                    return 1;
                }
                expected_len = 0;
            } else {
                pending[0] = b;
                pending_len = 1;
            }
        }
    }

    /* дописываем возможный незавершенный многобайтовый хвост в конце потока */
    if (pending_len > 0) {
        if (!append_output(hStdOut, out_buf, &out_pos, pending, pending_len)) {
            return 1;
        }
        has_unterminated_line = TRUE;
    }

    /* завершаем последнюю строку переводом строки, если она не оканчивалась на '\n' */
    if (has_unterminated_line) {
        const unsigned char nl = '\n';
        if (!append_output(hStdOut, out_buf, &out_pos, &nl, 1)) {
            return 1;
        }
    }

    if (!flush_output(hStdOut, out_buf, &out_pos)) {
        return 1;
    }

    log_pid("CHILD", "Finished processing");
    return 0;
}
