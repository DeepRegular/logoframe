#include "parallel.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

struct ResultHeader {
  char magic[8];
  int num_frames;
  int num_logos;
  int start;
  int end;
};

const char kMagic[8] = {'L', 'F', 'R', 'E', 'S', '0', '0', '1'};

// LogoCalc_savedata が 1 フレームごとに書く配列のすべて
const int kArrays = 9;
void frame_arrays(const LOGO_FRAMEREC &f, char *list[kArrays]) {
  list[0] = f.rate_logoon;
  list[1] = f.rate_fade;
  list[2] = f.flag_nosample;
  list[3] = f.flag_nofadesm;
  list[4] = f.rate_logooni1;
  list[5] = f.rate_logooni2;
  list[6] = f.rate_fadei1;
  list[7] = f.rate_fadei2;
  list[8] = f.rank_unclear;
}

ResultHeader make_header(const MLOGO_DATASET *logodata, const WorkerRange &range) {
  ResultHeader header;
  memset(&header, 0, sizeof(header));
  memcpy(header.magic, kMagic, sizeof(kMagic));
  header.num_frames = (int)logodata->image_frames;
  header.num_logos = logodata->num_deflogo;
  header.start = range.start;
  header.end = range.end;
  return header;
}

#ifdef _WIN32
HANDLE to_handle(long long value) { return (HANDLE)(intptr_t)value; }

bool write_all(long long pipe, const void *data, size_t size) {
  const char *p = (const char *)data;
  while (size > 0) {
    DWORD done = 0;
    const DWORD chunk = size > 65536 ? 65536 : (DWORD)size;
    if (!WriteFile(to_handle(pipe), p, chunk, &done, NULL) || done == 0) return false;
    p += done;
    size -= done;
  }
  return true;
}

bool read_all(long long pipe, void *data, size_t size) {
  char *p = (char *)data;
  while (size > 0) {
    DWORD done = 0;
    const DWORD chunk = size > 65536 ? 65536 : (DWORD)size;
    if (!ReadFile(to_handle(pipe), p, chunk, &done, NULL) || done == 0) return false;
    p += done;
    size -= done;
  }
  return true;
}

void close_pipe(long long pipe) { CloseHandle(to_handle(pipe)); }

void finish_process(long long process, bool kill) {
  if (kill) TerminateProcess(to_handle(process), 1);
  WaitForSingleObject(to_handle(process), INFINITE);
  CloseHandle(to_handle(process));
}
#else
bool write_all(long long pipe, const void *data, size_t size) {
  const char *p = (const char *)data;
  while (size > 0) {
    const ssize_t done = write((int)pipe, p, size);
    if (done <= 0) return false;
    p += done;
    size -= done;
  }
  return true;
}

bool read_all(long long pipe, void *data, size_t size) {
  char *p = (char *)data;
  while (size > 0) {
    const ssize_t done = read((int)pipe, p, size);
    if (done <= 0) return false;
    p += done;
    size -= done;
  }
  return true;
}

void close_pipe(long long pipe) { close((int)pipe); }

void finish_process(long long process, bool kill_it) {
  if (kill_it) kill((pid_t)process, SIGKILL);
  int status = 0;
  waitpid((pid_t)process, &status, 0);
}
#endif

bool receive(MLOGO_DATASET *logodata, const WorkerRange &range) {
  const ResultHeader expected = make_header(logodata, range);
  ResultHeader header;
  if (!read_all(range.pipe, &header, sizeof(header)) ||
      memcmp(&header, &expected, sizeof(header)) != 0) {
    return false;
  }
  for (int i = 0; i < LOGONUM_MAX; ++i) {
    if (logodata->all_logodata[i] == NULL) continue;
    char *list[kArrays];
    frame_arrays(logodata->all_logodata[i]->framedat, list);
    for (int k = 0; k < kArrays; ++k) {
      if (!read_all(range.pipe, list[k] + range.start, range.end - range.start)) {
        return false;
      }
    }
  }
  return true;
}

}  // namespace

bool parse_worker_range(const char *value, WorkerRange *range) {
  return value != NULL &&
      sscanf(value, "%d,%d,%lld", &range->start, &range->end, &range->pipe) == 3 &&
      range->start >= 0 && range->end > range->start && range->pipe >= 0;
}

bool send_worker_result(const MLOGO_DATASET *logodata, const WorkerRange &range) {
  const ResultHeader header = make_header(logodata, range);
  if (!write_all(range.pipe, &header, sizeof(header))) return false;
  for (int i = 0; i < LOGONUM_MAX; ++i) {
    if (logodata->all_logodata[i] == NULL) continue;
    char *list[kArrays];
    frame_arrays(logodata->all_logodata[i]->framedat, list);
    for (int k = 0; k < kArrays; ++k) {
      if (!write_all(range.pipe, list[k] + range.start, range.end - range.start)) {
        return false;
      }
    }
  }
  return true;
}

int count_cpu_threads() {
  const int count = (int)std::thread::hardware_concurrency();
  return count > 0 ? count : 1;
}

WorkerPool::~WorkerPool() {
  for (size_t i = 0; i < workers_.size(); ++i) {
    close_pipe(workers_[i].range.pipe);
    finish_process(workers_[i].process, true);
  }
}

bool WorkerPool::start(int argc, const char *argv[], int start, int end) {
  Worker worker;
  worker.range.start = start;
  worker.range.end = end;
  char value[96];
#ifdef _WIN32
  (void)argc;
  (void)argv;
  SECURITY_ATTRIBUTES inherit = {sizeof(inherit), NULL, TRUE};
  HANDLE read_end = NULL;
  HANDLE write_end = NULL;
  if (!CreatePipe(&read_end, &write_end, &inherit, 65536)) return false;
  SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);
  HANDLE null_device = CreateFileA("NUL", GENERIC_READ | GENERIC_WRITE,
      FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, NULL);

  // 引数の引用符を組み立て直さずに済むよう、自分のコマンドラインに足す
  snprintf(value, sizeof(value), " " PARALLEL_WORKER_OPTION " %d,%d,%lld",
      start, end, (long long)(intptr_t)write_end);
  std::string command = std::string(GetCommandLineA()) + value;
  std::vector<char> buffer(command.begin(), command.end());
  buffer.push_back(0);
  char self[4096];
  const DWORD length = GetModuleFileNameA(NULL, self, sizeof(self));

  STARTUPINFOA startup;
  PROCESS_INFORMATION process;
  memset(&startup, 0, sizeof(startup));
  memset(&process, 0, sizeof(process));
  startup.cb = sizeof(startup);
  startup.dwFlags = STARTF_USESTDHANDLES;
  startup.hStdInput = null_device;
  startup.hStdOutput = null_device;
  startup.hStdError = null_device;
  const BOOL ok = length > 0 && length < sizeof(self) &&
      CreateProcessA(self, buffer.data(), NULL, NULL, TRUE,
          0, NULL, NULL, &startup, &process);
  CloseHandle(write_end);
  if (null_device != INVALID_HANDLE_VALUE) CloseHandle(null_device);
  if (!ok) {
    CloseHandle(read_end);
    return false;
  }
  CloseHandle(process.hThread);
  worker.range.pipe = (long long)(intptr_t)read_end;
  worker.process = (long long)(intptr_t)process.hProcess;
#else
  int fds[2];
  if (pipe(fds) != 0) return false;
  fcntl(fds[0], F_SETFD, FD_CLOEXEC);
  snprintf(value, sizeof(value), "%d,%d,%d", start, end, fds[1]);
  std::vector<char *> args;
  for (int i = 0; i < argc; ++i) args.push_back(const_cast<char *>(argv[i]));
  args.push_back(const_cast<char *>(PARALLEL_WORKER_OPTION));
  args.push_back(value);
  args.push_back(NULL);
  const pid_t pid = fork();
  if (pid == 0) {
    const int null_device = open("/dev/null", O_RDWR);
    dup2(null_device, 0);
    dup2(null_device, 1);
    dup2(null_device, 2);
    execv("/proc/self/exe", args.data());
    _exit(127);
  }
  close(fds[1]);
  if (pid < 0) {
    close(fds[0]);
    return false;
  }
  worker.range.pipe = fds[0];
  worker.process = pid;
#endif
  workers_.push_back(worker);
  return true;
}

std::vector<WorkerPool::Range> WorkerPool::collect(MLOGO_DATASET *logodata) {
  std::vector<Range> failed;
  while (!workers_.empty()) {
    const Worker worker = workers_.front();
    const bool ok = receive(logodata, worker.range);
    close_pipe(worker.range.pipe);
    finish_process(worker.process, !ok);
    workers_.erase(workers_.begin());
    if (!ok) {
      const Range range = {worker.range.start, worker.range.end};
      failed.push_back(range);
    }
  }
  return failed;
}
