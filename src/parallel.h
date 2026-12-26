#ifndef LOGOFRAME_PARALLEL_H
#define LOGOFRAME_PARALLEL_H

#include <stdio.h>

#include "logo.h"
#include "logoset.h"
#include "logoset_mul.h"

#include <string>
#include <vector>

// 区間ごとに自分自身を別プロセスで起動し、フレームごとの計算結果を集める。
//
// スレッドではなくプロセスに分けるのは、AviSynth のソースフィルターに
// プロセス内で共有する変数を持つものがあるため。

// 子プロセスに渡す内部用オプション（値は "開始,終了,パイプ"）
#define PARALLEL_WORKER_OPTION "-parallel-worker"

struct WorkerRange {
  int start;
  int end;            // この番号は含まない
  long long pipe;

  WorkerRange() : start(0), end(0), pipe(-1) {}
};

bool parse_worker_range(const char *value, WorkerRange *range);

// 子プロセス側：計算済みの区間を親へ送る
bool send_worker_result(const MLOGO_DATASET *logodata, const WorkerRange &range);

int count_cpu_threads();

// 親プロセス側
class WorkerPool {
public:
  WorkerPool() {}
  ~WorkerPool();      // 残っている子プロセスは止める

  // 失敗したら false（その区間は呼び出し側で計算する）
  bool start(int argc, const char *argv[], int start, int end);

  struct Range { int start; int end; };
  // 全部の終了を待って結果を logodata へ入れ、失敗した区間を返す
  std::vector<Range> collect(MLOGO_DATASET *logodata);

private:
  struct Worker {
    WorkerRange range;     // pipe は読み出し側
    long long process;
  };
  std::vector<Worker> workers_;

  WorkerPool(const WorkerPool &);
  WorkerPool &operator=(const WorkerPool &);
};

#endif
