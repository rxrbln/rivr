// rivr - host independence, checked statically: C++ leaves the order of a
// call's arguments and of the operands of most binary operators open, and
// the C++ compilers choose differently. Reported is every expression with
// two such operands of which one writes (itself or through the functions it
// calls, virtual and indirect calls included) a variable or member that the
// other reads or writes: created instructions would take other numbers.
// An argument for a reference that is not const counts as written; locals
// are named local:NAME.
// Members count by their declaration whatever the object, so a report is a
// place to read, not a proof.
//   argorder FILE.cc -- FLAGS > FILE.facts    one translation unit's facts
//   argorder --report [-w NAME]... [-x NAME]... [-e PLACE] [-a] FACTS...
//     the report over all of them; -w: only conflicts in a member or variable
//     whose name has NAME; -x: a function of that name works on state of its
//     own (nothing it does counts for its callers); -e: the calls behind the
//     places that begin with PLACE; -a: every name of a conflict
// Built by tests/argorder.sh against the clang libraries, not by the Makefile.
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#include <clang/AST/ASTConsumer.h>
#include <clang/AST/RecursiveASTVisitor.h>
#include <clang/Frontend/CompilerInstance.h>
#include <clang/Frontend/FrontendAction.h>
#include <clang/Tooling/CompilationDatabase.h>
#include <clang/Tooling/Tooling.h>

#include <unistd.h>

#include <algorithm>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace clang;

namespace {

std::string cwd;  // with its slash: names are relative to it

// what an expression or a function body does: calls, writes, reads
struct Facts {
  std::set<std::string> calls, writes, reads;
  bool active() const { return !calls.empty() || !writes.empty(); }
};

struct Scan : RecursiveASTVisitor<Scan> {
  ASTContext& C;
  const SourceManager& SM;
  std::vector<Facts*> open;          // the function body and the operands around the visited node
  const FunctionDecl* fn = nullptr;  // exports only what is not local to it

  explicit Scan(ASTContext& c) : C(c), SM(c.getSourceManager()) {}
  bool shouldVisitTemplateInstantiations() const { return true; }
  bool shouldVisitImplicitCode() const { return true; }

  std::string at(SourceLocation l) {
    PresumedLoc p = SM.getPresumedLoc(SM.getExpansionLoc(l));
    if (p.isInvalid())
      return "?";
    std::string f = p.getFilename();
    if (f.rfind(cwd, 0) == 0)
      f.erase(0, cwd.size());
    if (f.rfind("./", 0) == 0)
      f.erase(0, 2);
    return f + ":" + std::to_string(p.getLine()) + ":" + std::to_string(p.getColumn());
  }
  // a function by its first declaration, each instance of a template by itself;
  // members and variables of a template's instances are one
  std::string id(const NamedDecl* d) {
    std::string n;
    if (auto* f = dyn_cast<FunctionDecl>(d)) {
      llvm::raw_string_ostream os(n);
      f->getNameForDiagnostic(os, C.getPrintingPolicy(), true);
      if (auto* p = f->getTemplateInstantiationPattern())
        f = p;
      d = f->getCanonicalDecl();
    } else {
      if (auto* v = dyn_cast<VarDecl>(d))
        if (auto* p = v->getTemplateInstantiationPattern())
          d = p;
      d = cast<NamedDecl>(d->getCanonicalDecl());
      n = d->getQualifiedNameAsString();
      // a local with its function, which it does not leave
      if (auto* v = dyn_cast<VarDecl>(d); v && v->isLocalVarDeclOrParm() && !v->isStaticLocal())
        if (auto* f = dyn_cast<FunctionDecl>(v->getDeclContext()))
          return "local:" + n + "@" + at(d->getLocation()) + "%" + id(f);
    }
    std::replace(n.begin(), n.end(), ' ', '_');
    return n + "@" + at(d->getLocation());
  }
  // a member's pattern in its template, so that all instances are one
  const FieldDecl* pattern(const FieldDecl* f) {
    if (auto* r = dyn_cast<CXXRecordDecl>(f->getParent()))
      if (auto* p = r->getTemplateInstantiationPattern())
        for (auto* pf : p->fields())
          if (pf->getFieldIndex() == f->getFieldIndex())
            return pf;
    return f;
  }
  bool local(const VarDecl* v) {
    if (!v->isLocalVarDeclOrParm() || v->isStaticLocal())
      return false;
    // a lambda's captures are variables of the function around it
    return !fn || v->getDeclContext() == fn;
  }
  // the variable or member an lvalue names: of a[i], *p and p->m's last member,
  // of a reference a call returns the object called on
  const NamedDecl* place(const Expr* e) {
    for (;;) {
      e = e->IgnoreParenCasts();
      if (auto* d = dyn_cast<DeclRefExpr>(e))
        return dyn_cast<VarDecl>(d->getDecl());
      if (auto* m = dyn_cast<MemberExpr>(e)) {
        if (auto* f = dyn_cast<FieldDecl>(m->getMemberDecl()))
          return pattern(f);
        return nullptr;
      }
      if (auto* a = dyn_cast<ArraySubscriptExpr>(e))
        e = a->getBase();
      else if (auto* u = dyn_cast<UnaryOperator>(e); u && (u->getOpcode() == UO_Deref || u->isIncrementDecrementOp()))
        e = u->getSubExpr();
      else if (auto* o = dyn_cast<CXXOperatorCallExpr>(e); o && o->getNumArgs())
        e = o->getArg(0);
      else if (auto* c = dyn_cast<CXXMemberCallExpr>(e); c && c->getImplicitObjectArgument())
        e = c->getImplicitObjectArgument();
      else if (auto* b = dyn_cast<BinaryOperator>(e); b && b->isAssignmentOp())
        e = b->getLHS();
      else
        return nullptr;
    }
  }
  // into every open set: the function exports no locals, operands keep them
  void note(const NamedDecl* d, bool write) {
    if (!d)
      return;
    auto* v = dyn_cast<VarDecl>(d);
    if (v && !write && v->getType().isConstQualified())
      return;
    std::string s = id(d);
    for (size_t k = 0; k < open.size(); k++) {
      if (k == 0 && fn && v && local(v))
        continue;
      (write ? open[k]->writes : open[k]->reads).insert(s);
    }
  }
  void call(const std::string& s) {
    for (Facts* f : open)
      f->calls.insert(s);
  }

  // the operands without an order among them are scanned on their own
  void unordered(const Expr* whole, std::vector<const Expr*> ops, const std::string& what) {
    std::vector<Facts> fs(ops.size());
    size_t active = 0, used = 0;
    for (size_t k = 0; k < ops.size(); k++) {
      open.push_back(&fs[k]);
      TraverseStmt(const_cast<Expr*>(ops[k]));
      open.pop_back();
      active += fs[k].active();
      used += fs[k].active() || !fs[k].reads.empty();
    }
    if (!active || used < 2)
      return;
    std::cout << "X " << at(whole->getExprLoc()) << " " << what << "\n";
    for (Facts& f : fs) {
      std::cout << "o\n";
      for (auto& s : f.calls)
        std::cout << "c " << s << "\n";
      for (auto& s : f.writes)
        std::cout << "w " << s << "\n";
      for (auto& s : f.reads)
        std::cout << "r " << s << "\n";
    }
  }
  static bool sequenced(BinaryOperatorKind k) {
    return k == BO_LAnd || k == BO_LOr || k == BO_Comma || k == BO_Shl || k == BO_Shr || k == BO_PtrMemD || k == BO_PtrMemI ||
           BinaryOperator::isAssignmentOp(k);
  }

  bool TraverseLambdaExpr(LambdaExpr* e) {
    // its body runs where it is called
    std::vector<Facts*> keep;
    keep.swap(open);
    const FunctionDecl* outer = fn;
    function(e->getCallOperator());
    fn = outer;
    open.swap(keep);
    return true;
  }
  bool TraverseCallExpr(CallExpr* e) { return callLike(e); }
  bool TraverseCXXMemberCallExpr(CXXMemberCallExpr* e) { return callLike(e); }
  bool TraverseCXXOperatorCallExpr(CXXOperatorCallExpr* e) {
    OverloadedOperatorKind k = e->getOperator();
    BinaryOperatorKind b = e->getNumArgs() == 2 && k != OO_Subscript && k != OO_Call ? BinaryOperator::getOverloadedOpcode(k) : BO_Comma;
    if (k != OO_Call && sequenced(b)) {
      VisitCallExpr(e);
      for (Expr* a : e->arguments())
        TraverseStmt(a);
      return true;
    }
    return callLike(e, k == OO_Call ? 1 : 0);
  }
  // the callee and the object are evaluated before the arguments
  bool callLike(CallExpr* e, unsigned first = 0) {
    VisitCallExpr(e);
    if (!e->getDirectCallee() || !isa<DeclRefExpr>(e->getCallee()->IgnoreParenImpCasts()))
      TraverseStmt(e->getCallee());
    std::vector<const Expr*> ops;
    const FunctionDecl* f = e->getDirectCallee();
    unsigned skip = f && isa<CXXOperatorCallExpr>(e) && isa<CXXMethodDecl>(f);
    for (unsigned k = 0; k < e->getNumArgs(); k++) {
      // a variable a reference parameter binds to is not read
      bool bound = f && k >= skip && k - skip < f->getNumParams() && f->getParamDecl(k - skip)->getType()->isReferenceType() &&
                   isa<DeclRefExpr>(e->getArg(k)->IgnoreParens());
      if (k < first)
        TraverseStmt(e->getArg(k));
      else if (!isa<CXXDefaultArgExpr>(e->getArg(k)) && !bound)
        ops.push_back(e->getArg(k));
    }
    unordered(e, ops, f ? f->getNameAsString() : "(indirect)");
    return true;
  }
  bool TraverseCXXConstructExpr(CXXConstructExpr* e) {
    call(id(e->getConstructor()));
    std::vector<const Expr*> ops;
    for (Expr* a : e->arguments())
      if (!isa<CXXDefaultArgExpr>(a))
        ops.push_back(a);
    if (e->isListInitialization())
      for (const Expr* a : ops)
        TraverseStmt(const_cast<Expr*>(a));
    else
      unordered(e, ops, e->getConstructor()->getNameAsString());
    return true;
  }
  bool TraverseBinaryOperator(BinaryOperator* e) {
    VisitBinaryOperator(e);
    if (sequenced(e->getOpcode())) {
      TraverseStmt(e->getLHS());
      TraverseStmt(e->getRHS());
    } else {
      unordered(e, {e->getLHS(), e->getRHS()}, e->getOpcodeStr().str());
    }
    return true;
  }
  bool TraverseCXXTemporaryObjectExpr(CXXTemporaryObjectExpr* e) { return TraverseCXXConstructExpr(e); }
  bool TraverseCompoundAssignOperator(CompoundAssignOperator* e) { return TraverseBinaryOperator(e); }

  bool VisitCallExpr(CallExpr* e) {
    if (const FunctionDecl* f = e->getDirectCallee()) {
      call(id(f));
      // an argument for a reference the callee may write through (not one it forwards)
      unsigned skip = isa<CXXOperatorCallExpr>(e) && isa<CXXMethodDecl>(f);
      bool forwards = f->isInStdNamespace();
      if (auto* p = f->getTemplateInstantiationPattern())
        for (auto* a : p->parameters())
          forwards |= a->isParameterPack();
      for (unsigned k = skip; k < e->getNumArgs() && k - skip < f->getNumParams() && !forwards; k++) {
        QualType t = f->getParamDecl(k - skip)->getType();
        if (t->isLValueReferenceType() && !t->getPointeeType().isConstQualified())
          note(place(e->getArg(k)), true);
      }
    } else if (!e->isTypeDependent()) {
      QualType t = e->getCallee()->getType();
      if (auto* p = t->getAs<PointerType>())
        t = p->getPointeeType();
      call("indirect:" + signature(t));
    }
    return true;
  }
  std::string signature(QualType t) {
    std::string s = t.getCanonicalType().getUnqualifiedType().getAsString();
    std::replace(s.begin(), s.end(), ' ', '_');
    return s;
  }
  bool VisitBinaryOperator(BinaryOperator* e) {
    if (e->isAssignmentOp())
      note(place(e->getLHS()), true);
    return true;
  }
  bool VisitUnaryOperator(UnaryOperator* e) {
    if (e->isIncrementDecrementOp())
      note(place(e->getSubExpr()), true);
    return true;
  }
  bool VisitDeclRefExpr(DeclRefExpr* e) {
    if (auto* v = dyn_cast<VarDecl>(e->getDecl()))
      note(v, false);
    // a function whose address is taken is what an indirect call may reach
    else if (auto* f = dyn_cast<FunctionDecl>(e->getDecl()); f && !isa<CXXMethodDecl>(f))
      std::cout << "a indirect:" << signature(f->getType()) << " " << id(f) << "\n";
    return true;
  }
  bool VisitMemberExpr(MemberExpr* e) {
    if (auto* f = dyn_cast<FieldDecl>(e->getMemberDecl()))
      note(pattern(f), false);
    return true;
  }

  void function(const FunctionDecl* f) {
    if (!f->doesThisDeclarationHaveABody() || f->isDependentContext())
      return;
    Facts body;
    fn = f;
    open.push_back(&body);
    if (auto* c = dyn_cast<CXXConstructorDecl>(f))
      for (auto* i : c->inits())  // the new object's members are no one's yet
        TraverseStmt(i->getInit());
    TraverseStmt(f->getBody());
    open.pop_back();
    std::string me = id(f);
    std::cout << "F " << me << "\n";
    for (auto& s : body.calls)
      std::cout << "c " << s << "\n";
    for (auto& s : body.writes)
      std::cout << "w " << s << "\n";
    for (auto& s : body.reads)
      std::cout << "r " << s << "\n";
    if (auto* m = dyn_cast<CXXMethodDecl>(f))
      for (auto* o : m->overridden_methods())
        std::cout << "v " << id(o) << " " << me << "\n";
  }
  bool TraverseFunctionDecl(FunctionDecl* f) { return top(f); }
  bool TraverseCXXMethodDecl(CXXMethodDecl* f) { return top(f); }
  bool TraverseCXXConstructorDecl(CXXConstructorDecl* f) { return top(f); }
  bool TraverseCXXDestructorDecl(CXXDestructorDecl* f) { return top(f); }
  bool TraverseCXXConversionDecl(CXXConversionDecl* f) { return top(f); }
  bool top(FunctionDecl* f) {
    std::vector<Facts*> keep;
    keep.swap(open);
    const FunctionDecl* outer = fn;
    function(f);
    fn = outer;
    open.swap(keep);
    return true;
  }
};

struct Consumer : ASTConsumer {
  void HandleTranslationUnit(ASTContext& c) override { Scan(c).TraverseDecl(c.getTranslationUnitDecl()); }
};
struct Action : ASTFrontendAction {
  std::unique_ptr<ASTConsumer> CreateASTConsumer(CompilerInstance&, StringRef) override { return std::make_unique<Consumer>(); }
};

// the report: names as numbers, sets as sorted vectors
struct Report {
  std::map<std::string, unsigned> ids;
  std::vector<std::string> names;
  struct Fn {
    std::vector<unsigned> calls, w, r;
  };
  std::vector<Fn> fns;  // by the name's number (a variable's entry stays empty)
  unsigned num(const std::string& s) {
    auto it = ids.find(s);
    if (it != ids.end())
      return it->second;
    ids[s] = (unsigned)names.size();
    names.push_back(s);
    fns.emplace_back();
    return (unsigned)names.size() - 1;
  }
  std::vector<int> owner;  // of a local: its function
  // from without the locals of function f (NONE: all)
  static const int NONE = -2;
  bool add(std::vector<unsigned>& to, const std::vector<unsigned>& from, int f) {
    size_t n = to.size();
    std::vector<unsigned> out;
    std::set_union(to.begin(), to.end(), from.begin(), from.end(), std::back_inserter(out));
    out.erase(std::remove_if(out.begin(), out.end(), [&](unsigned x) { return owner[x] == f; }), out.end());
    to.swap(out);
    return to.size() != n;
  }
  static void norm(std::vector<unsigned>& v) {
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
  }
  struct Operand {
    std::vector<unsigned> calls, w, r;
  };
  struct Site {
    std::string what;
    std::vector<Operand> ops;
  };
  std::map<std::string, Site> sites;  // a header's and a template's once

  void read(const char* path) {
    std::ifstream in(path);
    std::string line;
    int f = -1;  // the function or the place the lines belong to
    Site* s = nullptr;
    while (std::getline(in, line)) {
      if (line.size() < 1)
        continue;
      char k = line[0];
      std::string rest = line.size() > 2 ? line.substr(2) : "";
      if (k == 'F') {
        unsigned n = num(rest);
        f = (int)n;
        s = nullptr;
      } else if (k == 'X') {
        // instances of a template repeat a place: the last one's operands
        size_t sp = rest.find(' ');
        s = &sites[rest.substr(0, sp)];
        s->what = rest.substr(sp + 1);
        s->ops.clear();
        f = -1;
      } else if (k == 'o') {
        s->ops.emplace_back();
      } else if (k == 'v' || k == 'a') {
        size_t sp = rest.find(' ');
        unsigned from = num(rest.substr(0, sp)), to = num(rest.substr(sp + 1));
        fns[from].calls.push_back(to);
      } else {
        unsigned n = num(rest);
        if (f >= 0)
          (k == 'c' ? fns[f].calls : k == 'w' ? fns[f].w
                                              : fns[f].r)
              .push_back(n);
        else if (s && !s->ops.empty())
          (k == 'c' ? s->ops.back().calls : k == 'w' ? s->ops.back().w
                                                     : s->ops.back().r)
              .push_back(n);
      }
    }
  }
  std::vector<Fn> direct;  // before the closure
  // the calls from function c to one that itself reads or writes x
  std::string path(unsigned c, unsigned x) {
    std::vector<int> from(fns.size(), -1);
    std::vector<unsigned> work{c};
    from[c] = (int)c;
    for (size_t k = 0; k < work.size(); k++) {
      unsigned g = work[k];
      const Fn& d = direct[g];
      bool w = std::binary_search(d.w.begin(), d.w.end(), x);
      if (w || std::binary_search(d.r.begin(), d.r.end(), x)) {
        std::string out = w ? " writes" : " reads";
        for (unsigned q = g;; q = (unsigned)from[q]) {
          out = " > " + names[q].substr(0, names[q].find('@')) + out;
          if (q == c)
            return out;
        }
      }
      for (unsigned n : d.calls)
        if (from[n] < 0) {
          from[n] = (int)g;
          work.push_back(n);
        }
    }
    return "";
  }
  size_t limit = 4;  // names printed per place
  int run(const std::vector<std::string>& only, const std::vector<std::string>& apart, const std::string& explain) {
    for (Fn& f : fns) {
      norm(f.calls);
      norm(f.w);
      norm(f.r);
      for (auto& x : apart)
        if (names[&f - fns.data()].find(x) != std::string::npos)
          f = Fn();
    }
    direct = fns;
    owner.assign(names.size(), -1);
    for (size_t k = 0; k < names.size(); k++)
      if (size_t p = names[k].find('%'); p != std::string::npos)
        if (auto it = ids.find(names[k].substr(p + 1)); it != ids.end())
          owner[k] = (int)it->second;
    // what each function writes and reads with all it calls, to the fixpoint
    for (bool again = true; again;) {
      again = false;
      for (Fn& f : fns)
        for (unsigned c : f.calls)
          if (&fns[c] != &f) {
            int me = (int)(&f - fns.data());
            again |= add(f.w, fns[c].w, me);
            again |= add(f.r, fns[c].r, me);
          }
    }
    unsigned found = 0;
    for (auto& [at, s] : sites) {
      for (Operand& o : s.ops) {
        norm(o.w);
        norm(o.r);
        for (unsigned c : o.calls) {
          add(o.w, fns[c].w, NONE);
          add(o.r, fns[c].r, NONE);
        }
      }
      auto wanted = [&](unsigned c) {
        for (auto& o : only)
          if (names[c].find(o) != std::string::npos)
            return true;
        return only.empty();
      };
      std::vector<unsigned> clash;
      std::string mask(s.ops.size(), '0');  // the operands in a conflict
      for (size_t i = 0; i < s.ops.size(); i++)
        for (size_t j = 0; j < s.ops.size(); j++) {
          if (i == j)
            continue;
          const Operand &a = s.ops[i], &b = s.ops[j];
          std::vector<unsigned> pair;
          std::set_intersection(a.w.begin(), a.w.end(), b.r.begin(), b.r.end(), std::back_inserter(pair));
          std::set_intersection(a.w.begin(), a.w.end(), b.w.begin(), b.w.end(), std::back_inserter(pair));
          pair.erase(std::remove_if(pair.begin(), pair.end(), [&](unsigned c) { return !wanted(c); }), pair.end());
          if (!pair.empty())
            mask[i] = mask[j] = '1';
          clash.insert(clash.end(), pair.begin(), pair.end());
        }
      norm(clash);
      if (clash.empty())
        continue;
      found++;
      if (at.rfind(explain, 0) == 0 && !explain.empty())
        for (size_t i = 0; i < s.ops.size(); i++)
          for (unsigned c : s.ops[i].calls)
            if (std::string p = path(c, clash[0]); !p.empty())
              std::cout << "  operand " << i << ":" << p << "\n";
      std::cout << at << ": " << s.what << " " << mask << ":";
      for (size_t k = 0; k < clash.size() && k < limit; k++)
        std::cout << " " << names[clash[k]].substr(0, names[clash[k]].find('@'));
      if (clash.size() > limit)
        std::cout << " +" << clash.size() - limit;
      std::cout << "\n";
    }
    std::cerr << found << " places\n";
    return found != 0;
  }
};

}  // namespace

int main(int argc, const char** argv) {
  if (argc > 1 && std::string(argv[1]) == "--report") {
    Report r;
    std::vector<std::string> only, apart;
    std::string explain;
    for (int k = 2; k < argc; k++)
      if (std::string(argv[k]) == "-w" && k + 1 < argc)
        only.push_back(argv[++k]);
      else if (std::string(argv[k]) == "-x" && k + 1 < argc)
        apart.push_back(argv[++k]);
      else if (std::string(argv[k]) == "-a")
        r.limit = ~(size_t)0;
      else if (std::string(argv[k]) == "-e" && k + 1 < argc)
        explain = argv[++k];
      else
        r.read(argv[k]);
    return r.run(only, apart, explain);
  }
  std::string err;
  auto db = tooling::FixedCompilationDatabase::loadFromCommandLine(argc, argv, err);
  if (!db || argc < 2) {
    std::cerr << "usage: argorder FILE.cc -- FLAGS | argorder --report [-w NAME]... [-x NAME]... [-e PLACE] [-a] FACTS...\n";
    return 2;
  }
  if (char* d = getcwd(nullptr, 0)) {
    cwd = std::string(d) + "/";
    free(d);
  }
  tooling::ClangTool tool(*db, {argv[1]});
  return tool.run(tooling::newFrontendActionFactory<Action>().get());
}
