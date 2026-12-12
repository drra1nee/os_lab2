#include "common.h"

/* удаление символов перевода строки */
static void trim_newline(char *str) {
    size_t len = strlen(str);
    while (len > 0 && (str[len - 1] == '\r' || str[len - 1] == '\n')) {
        str[--len] = '\0';
    }
}

/* безопасное чтение имени файла с очисткой хвоста строки и UTF-8 BOM */
static BOOL read_filename(char *buf, size_t size) {
    if (!fgets(buf, (int)size, stdin)) {
        return FALSE;
    }
    size_t len = strlen(buf);
    if (len > 0 && buf[len - 1] != '\n') {
        int ch;
        while ((ch = getchar()) != '\n' && ch != EOF) {
            /* пропускаем остаток слишком длинного имени */
        }
    }
    trim_newline(buf);
    /* удаление возможного UTF-8 BOM в начале ввода */
    while ((unsigned char)buf[0] == 0xEF &&
           (unsigned char)buf[1] == 0xBB &&
           (unsigned char)buf[2] == 0xBF) {
        memmove(buf, buf + 3, strlen(buf + 3) + 1);
    }
    return buf[0] != '\0';
}

/* запуск дочернего процесса с перенаправлением stdin на канал и stdout на файл */
static BOOL spawn_child(const char *exe_name, HANDLE hInput, HANDLE hOutput, PROCESS_INFORMATION *pi) {
    STARTUPINFOA si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.hStdInput = hInput;   /* stdin дочернего процесса: чтение из канала */
    si.hStdOutput = hOutput; /* stdout дочернего процесса: запись в файл */
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE); /* stderr: вывод логов в консоль */
    si.dwFlags |= STARTF_USESTDHANDLES;

    ZeroMemory(pi, sizeof(*pi));

    char cmd[MAX_PATH];
    snprintf(cmd, sizeof(cmd), "%s", exe_name);

    return CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, pi);
}

int main() {
    /* настройка кодировки UTF-8 в консоли для корректного вывода */
    SetConsoleCP(CP_UTF8);
    SetConsoleOutputCP(CP_UTF8);

    log_pid("PARENT", "Starting lab2 (Variant 18)");

    char file1[MAX_PATH];
    char file2[MAX_PATH];

    /* имя файла для child1 */
    printf("Enter filename for Child 1: ");
    fflush(stdout);
    if (!read_filename(file1, sizeof(file1))) return 1;

    /* имя файла для child2 */
    printf("Enter filename for Child 2: ");
    fflush(stdout);
    if (!read_filename(file2, sizeof(file2))) return 1;

    /* атрибуты безопасности */
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(SECURITY_ATTRIBUTES);
    sa.bInheritHandle = TRUE;
    sa.lpSecurityDescriptor = NULL;

    /* открытие выходного файла для child1 (наследуемый дескриптор) */
    HANDLE hFile1 = CreateFileA(file1, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile1 == INVALID_HANDLE_VALUE) {
        print_error("CreateFile failed for file1");
        return 1;
    }

    /* создание канала pipe1 для передачи данных в child1 */
    HANDLE hPipe1Read = NULL, hPipe1Write = NULL;
    if (!CreatePipe(&hPipe1Read, &hPipe1Write, &sa, 0)) {
        print_error("CreatePipe 1 failed");
        CloseHandle(hFile1);
        return 1;
    }
    /* дескриптор записи родителя не должен наследоваться потомком */
    SetHandleInformation(hPipe1Write, HANDLE_FLAG_INHERIT, 0);

    /* запуск первого дочернего процесса */
    PROCESS_INFORMATION pi1;
    if (!spawn_child("child1.exe", hPipe1Read, hFile1, &pi1)) {
        print_error("Failed to spawn child1.exe");
        CloseHandle(hPipe1Read);
        CloseHandle(hPipe1Write);
        CloseHandle(hFile1);
        return 1;
    }
    /* закрываем дескрипторы чтения и файла в родителе - они переданы потомку */
    CloseHandle(hPipe1Read);
    CloseHandle(hFile1);
    printf("[PARENT] Spawned child1 (PID %lu) for file '%s'\n", pi1.dwProcessId, file1);

    /* открытие выходного файла для child2 */
    HANDLE hFile2 = CreateFileA(file2, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile2 == INVALID_HANDLE_VALUE) {
        print_error("CreateFile failed for file2");
        CloseHandle(hPipe1Write);
        WaitForSingleObject(pi1.hProcess, INFINITE);
        CloseHandle(pi1.hThread);
        CloseHandle(pi1.hProcess);
        return 1;
    }

    /* создание канала pipe2 для передачи данных в child2 */
    HANDLE hPipe2Read = NULL, hPipe2Write = NULL;
    if (!CreatePipe(&hPipe2Read, &hPipe2Write, &sa, 0)) {
        print_error("CreatePipe 2 failed");
        CloseHandle(hPipe1Write);
        CloseHandle(hFile2);
        WaitForSingleObject(pi1.hProcess, INFINITE);
        CloseHandle(pi1.hThread);
        CloseHandle(pi1.hProcess);
        return 1;
    }
    SetHandleInformation(hPipe2Write, HANDLE_FLAG_INHERIT, 0);

    /* запуск второго дочернего процесса */
    PROCESS_INFORMATION pi2;
    if (!spawn_child("child2.exe", hPipe2Read, hFile2, &pi2)) {
        print_error("Failed to spawn child2.exe");
        CloseHandle(hPipe2Read);
        CloseHandle(hPipe2Write);
        CloseHandle(hPipe1Write);
        CloseHandle(hFile2);
        WaitForSingleObject(pi1.hProcess, INFINITE);
        CloseHandle(pi1.hThread);
        CloseHandle(pi1.hProcess);
        return 1;
    }
    /* закрываем дескрипторы чтения и файла в родителе */
    CloseHandle(hPipe2Read);
    CloseHandle(hFile2);
    printf("[PARENT] Spawned child2 (PID %lu) for file '%s'\n", pi2.dwProcessId, file2);

    printf("\nEnter lines (empty line to finish):\n");
    char chunk[BUFFER_SIZE];
    size_t line_index = 0;
    BOOL in_line = FALSE;
    HANDLE target_pipe = NULL;

    /* потоковое чтение строк произвольной длины без выхода за буфер
       и передача всей длинной строки одному и тому же потомку (вариант 18) */
    while (fgets(chunk, sizeof(chunk), stdin)) {
        size_t len = strlen(chunk);
        if (len == 0) {
            continue;
        }

        BOOL has_newline = (chunk[len - 1] == '\n');

        if (!in_line) {
            /* пустая строка завершает ввод */
            if (chunk[0] == '\n' ||
                (chunk[0] == '\r' && (chunk[1] == '\n' || chunk[1] == '\0'))) {
                break;
            }

            line_index++;
            /* нечетные строки отправляются в pipe1, четные - в pipe2 */
            if (line_index % 2 != 0) {
                target_pipe = hPipe1Write;
                printf("[PARENT] Line %zu (odd) -> child1\n", line_index);
            } else {
                target_pipe = hPipe2Write;
                printf("[PARENT] Line %zu (even) -> child2\n", line_index);
            }
            in_line = TRUE;
        }

        /* исключаем '\n' и хвостовые '\r' без записи за пределы буфера */
        size_t send_len = len;
        if (has_newline) {
            send_len--;
        }
        while (send_len > 0 && chunk[send_len - 1] == '\r') {
            send_len--;
        }

        if (send_len > 0) {
            if (!write_all(target_pipe, chunk, (DWORD)send_len)) {
                print_error("WriteFile to pipe failed");
                in_line = FALSE;
                target_pipe = NULL;
                break;
            }
        }

        if (has_newline) {
            if (!write_all(target_pipe, "\n", 1)) {
                print_error("WriteFile newline to pipe failed");
                in_line = FALSE;
                target_pipe = NULL;
                break;
            }
            in_line = FALSE;
            target_pipe = NULL;
        }
    }

    /* если последняя строка завершилась по EOF без '\n', завершаем её переводом строки */
    if (in_line && target_pipe != NULL) {
        if (!write_all(target_pipe, "\n", 1)) {
            print_error("WriteFile final newline to pipe failed");
        }
    }

    log_pid("PARENT", "Input completed, closing pipes");
    CloseHandle(hPipe1Write);
    CloseHandle(hPipe2Write);

    /* ожидание завершения обоих дочерних процессов */
    HANDLE children[2] = { pi1.hProcess, pi2.hProcess };
    WaitForMultipleObjects(2, children, TRUE, INFINITE);

    /* закрытие дескрипторов дочерних процессов и их первичных потоков */
    CloseHandle(pi1.hThread);
    CloseHandle(pi1.hProcess);
    CloseHandle(pi2.hThread);
    CloseHandle(pi2.hProcess);

    log_pid("PARENT", "All child processes finished. Exiting");
    return 0;
}
