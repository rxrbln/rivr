// rivr - rates of the static branch heuristics fitted to profiles: the lines
// "bh WEIGHT SHARE name:dir ..." of rivr -fprofile-use=F --branch-stats (dir 1
// predicts the first successor, whose share of the branch's runs is SHARE; other
// values are measures, a rate then that of the value 1), one
// file per program (tests/bench/branchcorpus.sh). Combining evidence by
// Dempster-Shafer adds the heuristics' log-odds, so the rates of maximum
// likelihood are those of a logistic regression without intercept (rates from a
// corpus as Calder et al., TOPLAS 1997); each program weighs the same, and the
// fit is checked on programs it has not seen (cross-validation), which also picks
// the ridge penalty that keeps rates of little evidence near one half. "lp WEIGHT
// CYCLIC BLOCKS" lines give the loops' measured cyclic probabilities.
// usage: branchfit [--rates name=RATE,...] [--hold] [--group] FILE... [--test FILE...]
// (--hold keeps the given rates and fits only the heuristics without one; the
// programs after each --group weigh the same together as each other group's, e.g.
// a language's; those after --test are only predicted, by the fit of the others)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct Ev {
  unsigned h;
  double dir;
};
struct Row {
  double w, q;
  size_t ev, n;
};
struct Loop {
  double w, cyc;
};
struct Prog {
  size_t row, n, group;
  bool test;
};

constexpr unsigned ROUNDS = 16;
// ridge penalties tried, per program of weight
constexpr double RIDGES[] = {0, 1e-4, 1e-3, 3e-3, 1e-2, 3e-2, 1e-1, 3e-1};
unsigned FOLDS = 10;
std::vector<std::string> names;
std::vector<Ev> evs;
std::vector<Row> rows;
std::vector<Loop> loops;
std::vector<Prog> progs;
// --hold: the given rates (log-odds) and which heuristics have one
std::vector<double> given;
std::vector<char> held;

unsigned nameOf(const std::string& s) {
  for (unsigned h = 0; h < names.size(); h++)
    if (names[h] == s)
      return h;
  names.push_back(s);
  return names.size() - 1;
}

double sigmoid(double x) { return 1 / (1 + std::exp(-x)); }
double logit(double p) { return std::log(p / (1 - p)); }

double score(const Row& r, const std::vector<double>& th) {
  double s = 0;
  for (size_t k = r.ev; k < r.ev + r.n; k++)
    s += evs[k].dir * th[evs[k].h];
  return s;
}

// solves a x = b by Gaussian elimination with partial pivoting
void solve(std::vector<std::vector<double>>& a, std::vector<double>& b) {
  size_t n = b.size();
  for (size_t c = 0; c < n; c++) {
    size_t p = c;
    for (size_t r = c + 1; r < n; r++)
      if (std::fabs(a[r][c]) > std::fabs(a[p][c]))
        p = r;
    std::swap(a[c], a[p]);
    std::swap(b[c], b[p]);
    for (size_t r = c + 1; r < n; r++) {
      double m = a[r][c] / a[c][c];
      for (size_t k = c; k < n; k++)
        a[r][k] -= m * a[c][k];
      b[r] -= m * b[c];
    }
  }
  for (size_t c = n; c-- > 0;) {
    for (size_t k = c + 1; k < n; k++)
      b[c] -= a[c][k] * b[k];
    b[c] /= a[c][c];
  }
}

// Newton's method on the weighted log-likelihood of the programs not in the fold
std::vector<double> fit(unsigned fold, double ridge) {
  size_t n = names.size();
  std::vector<double> th(n, 0);
  for (size_t h = 0; h < n; h++)
    if (held[h])
      th[h] = given[h];
  for (unsigned it = 0; it < ROUNDS; it++) {
    std::vector<double> g(n, 0);
    std::vector<std::vector<double>> hs(n, std::vector<double>(n, 0));
    for (size_t pi = 0; pi < progs.size(); pi++) {
      if (pi % FOLDS == fold || progs[pi].test)
        continue;
      for (size_t i = progs[pi].row; i < progs[pi].row + progs[pi].n; i++) {
        const Row& r = rows[i];
        double p = sigmoid(score(r, th));
        for (size_t k = r.ev; k < r.ev + r.n; k++) {
          g[evs[k].h] += r.w * (r.q - p) * evs[k].dir;
          for (size_t j = r.ev; j < r.ev + r.n; j++)
            hs[evs[k].h][evs[j].h] += r.w * p * (1 - p) * evs[k].dir * evs[j].dir;
        }
      }
    }
    for (size_t h = 0; h < n; h++) {
      g[h] -= ridge * progs.size() * th[h];
      hs[h][h] += ridge * progs.size() + 1e-9;
      if (held[h]) {
        g[h] = 0;
        for (size_t k = 0; k < n; k++)
          hs[h][k] = hs[k][h] = k == h;
      }
    }
    solve(hs, g);
    for (size_t h = 0; h < n; h++)
      th[h] += g[h];
  }
  return th;
}

// each heuristic's share of right predictions by itself, over the programs not in the fold
std::vector<double> marginals(unsigned fold, std::vector<double>* weight = nullptr, std::vector<size_t>* count = nullptr) {
  size_t n = names.size();
  std::vector<double> hit(n, 0), w(n, 0);
  if (count)
    count->assign(n, 0);
  for (size_t pi = 0; pi < progs.size(); pi++) {
    if (pi % FOLDS == fold || progs[pi].test)
      continue;
    for (size_t i = progs[pi].row; i < progs[pi].row + progs[pi].n; i++)
      for (size_t k = rows[i].ev; k < rows[i].ev + rows[i].n; k++) {
        w[evs[k].h] += rows[i].w;
        hit[evs[k].h] += rows[i].w * (evs[k].dir > 0 ? rows[i].q : 1 - rows[i].q);
        if (count)
          (*count)[evs[k].h]++;
      }
  }
  for (size_t h = 0; h < n; h++)
    hit[h] = w[h] > 0 ? logit(std::min(std::max(hit[h] / w[h], 1e-6), 1 - 1e-6)) : 0;
  if (weight)
    *weight = w;
  return hit;
}

struct Loss {
  double miss = 0, bits = 0, best = 0;
};

// the missed share of the fold's (or the test programs') branches' runs and the
// bits per run, by the rates th
void lossOf(unsigned fold, const std::vector<double>& th, Loss& l, bool test = false) {
  for (size_t pi = 0; pi < progs.size(); pi++) {
    if (progs[pi].test != test || (!test && pi % FOLDS != fold))
      continue;
    for (size_t i = progs[pi].row; i < progs[pi].row + progs[pi].n; i++) {
      const Row& r = rows[i];
      double p = std::min(std::max(sigmoid(score(r, th)), 1e-9), 1 - 1e-9);
      l.miss += r.w * (p > 0.5 ? 1 - r.q : p < 0.5 ? r.q
                                                   : 0.5);
      l.bits -= r.w * (r.q * std::log2(p) + (1 - r.q) * std::log2(1 - p));
      l.best += r.w * std::min(r.q, 1 - r.q);
    }
  }
}

}  // namespace

int main(int argc, char** argv) {
  std::vector<size_t> groups(1, 0);
  std::string rates;
  bool test = false, hold = false;
  for (int a = 1; a < argc; a++) {
    std::string arg = argv[a];
    if (arg == "--rates" && a + 1 < argc) {
      rates = argv[++a];
      continue;
    }
    if (arg == "--hold") {
      hold = true;
      continue;
    }
    if (arg == "--group" || arg == "--test") {
      groups.push_back(0);
      test = arg == "--test";
      continue;
    }
    std::ifstream in(arg);
    std::string line, tag, e;
    Prog p = {rows.size(), 0, groups.size() - 1, test};
    double total = 0;
    size_t loop0 = loops.size();
    while (std::getline(in, line)) {
      std::istringstream ls(line);
      ls >> tag;
      if (tag == "lp") {
        Loop l;
        if (ls >> l.w >> l.cyc)
          loops.push_back(l);
        continue;
      }
      Row r = {0, 0, evs.size(), 0};
      if (tag != "bh" || !(ls >> r.w >> r.q))
        continue;
      while (ls >> e) {
        size_t c = e.find(':');
        double dir = c == std::string::npos ? 0 : atof(e.c_str() + c + 1);
        if (dir)
          evs.push_back({nameOf(e.substr(0, c)), dir});
      }
      r.n = evs.size() - r.ev;
      if (!r.n || !(r.w > 0))
        continue;
      total += r.w;
      rows.push_back(r);
    }
    p.n = rows.size() - p.row;
    if (!p.n)
      continue;
    // a program's branches weigh one in total, its loops by their share of them
    for (size_t i = p.row; i < rows.size(); i++)
      rows[i].w /= total;
    for (size_t i = loop0; i < loops.size(); i++)
      loops[i].w /= total;
    groups.back()++;
    progs.push_back(p);
  }
  double np = 0, nt = 0;
  size_t trained = groups.size() - test;
  for (const Prog& p : progs) {
    double scale = p.test ? 1 : (progs.size() - groups.back() * test) / (double)(trained * groups[p.group]);
    nt += p.test;
    if (p.test)
      continue;
    for (size_t i = p.row; i < p.row + p.n; i++)
      rows[i].w *= scale;
    np += scale;
  }
  if (progs.size() < 2) {
    fprintf(stderr, "branchfit: at least two programs with branches needed\n");
    return 1;
  }
  // few programs: each one left out in turn
  if (progs.size() < FOLDS)
    FOLDS = progs.size();
  size_t n = names.size();
  given.assign(n, 0);
  held.assign(n, 0);
  for (size_t at = 0; at < rates.size();) {
    size_t end = std::min(rates.find(',', at), rates.size()), eq = rates.find('=', at);
    if (eq < end) {
      unsigned h = nameOf(rates.substr(at, eq - at));
      if (h < n) {
        given[h] = logit(atof(rates.c_str() + eq + 1));
        held[h] = hold;
      }
    }
    at = end + 1;
  }
  if (names.size() != n) {
    fprintf(stderr, "branchfit: --rates names a heuristic without branches\n");
    return 1;
  }

  // FOLDS is no program's fold: the fit of all programs
  std::vector<double> w;
  std::vector<size_t> count;
  double ridge = 0, least = 0;
  for (double r : RIDGES) {
    Loss l;
    for (unsigned k = 0; k < FOLDS; k++)
      lossOf(k, fit(k, r), l);
    if (r == RIDGES[0] || l.bits < least) {
      ridge = r;
      least = l.bits;
    }
  }
  std::vector<double> all = fit(FOLDS, ridge), marg = marginals(FOLDS, &w, &count), none(n, 0);
  std::vector<double> lo = all, hi = all;
  Loss fitted, margl, givenl, nonel;
  for (unsigned k = 0; k < FOLDS; k++) {
    std::vector<double> th = fit(k, ridge);
    for (size_t h = 0; h < n; h++) {
      lo[h] = std::min(lo[h], th[h]);
      hi[h] = std::max(hi[h], th[h]);
    }
    lossOf(k, th, fitted);
    lossOf(k, marginals(k), margl);
    lossOf(k, given, givenl);
    lossOf(k, none, nonel);
  }
  printf("%zu programs in %zu groups, %zu branches with evidence, ridge %g\n", progs.size(), groups.size(), rows.size(), ridge);
  printf("%-8s %8s %7s %7s %7s %14s %7s\n", "", "branches", "weight", "alone", "fitted", "over the folds", "given");
  for (size_t h = 0; h < n; h++)
    printf("%-8s %8zu %6.1f%% %6.1f%% %7.3f %6.3f..%.3f %7.3f\n", names[h].c_str(), count[h], 100 * w[h] / np, 100 * sigmoid(marg[h]),
           sigmoid(all[h]), sigmoid(lo[h]), sigmoid(hi[h]), sigmoid(given[h]));
  printf("\nprograms not fitted on (%u folds): missed runs, bits per run\n", FOLDS);
  auto show = [&](const char* name, const Loss& l) { printf("%-22s %5.1f%% %6.3f\n", name, 100 * l.miss / np, l.bits / np); };
  show("fitted", fitted);
  show("each heuristic alone", margl);
  show("given rates", givenl);
  show("no heuristics", nonel);
  printf("%-22s %5.1f%%\n", "a perfect prediction", 100 * fitted.best / np);
  if (nt > 0) {
    Loss tf, tg;
    lossOf(0, all, tf, true);
    lossOf(0, given, tg, true);
    np = nt;
    printf("\nthe %g test programs: missed runs, bits per run\n", nt);
    show("fitted on the others", tf);
    show("given rates", tg);
    printf("%-22s %5.1f%%\n", "a perfect prediction", 100 * tf.best / np);
  }

  // the loops' cyclic probabilities, by loop and by the weight of their headers
  std::sort(loops.begin(), loops.end(), [](const Loop& a, const Loop& b) { return a.cyc < b.cyc; });
  double lw = 0, acc = 0;
  for (const Loop& l : loops)
    lw += l.w;
  static const double quantiles[] = {0.1, 0.25, 0.5, 0.75};
  printf("\n%zu loops' cyclic probabilities at the quantiles (by loop, by weight):", loops.size());
  size_t qi = 0, i = 0;
  for (double q : quantiles) {
    for (; i < loops.size() && acc + loops[i].w < q * lw; i++)
      acc += loops[i].w;
    qi = (size_t)(q * loops.size());
    if (loops.size())
      printf(" %g%%: %.3f, %.3f;", 100 * q, loops[std::min(qi, loops.size() - 1)].cyc, loops[std::min(i, loops.size() - 1)].cyc);
  }
  printf("\n");
  return 0;
}
