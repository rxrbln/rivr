// rivr - the global objects of JavaScript
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "examples/vm/jsjit.h"

void JSRuntime::initBuiltins() {
  nativeRealm = curRealm;
  const bool first = !curRealm, hadGc = gcEnabled, hadSpecies = customSpecies;  // the later ones share names, symbols and shapes with it
  if (first && builtinsInitialized)
    return;
  builtinsInitialized = true;
  gcEnabled = false;
  auto newBuiltinObj = [&](JSObject* parent, bool isProto = true) { return newBuiltinObjH(this, parent, isProto); };
  auto setBuiltinProp = [&](JSObject* o, u32 pid, JSVal val) { setBuiltinPropH(this, o, pid, val); };
  objProto = newBuiltinObj(nullptr);
  arrProto = newBuiltinObj(objProto);
  setBuiltinProp(arrProto, propLength, fromNum(0.0));
  propMeta[arrProto][propLength] = PropMeta{true, false, false};
  taProto = newBuiltinObj(objProto);
  u8Proto = newBuiltinObj(taProto);
  bufProto = enableNodeHostAPIs ? newBuiltinObj(u8Proto) : nullptr;
  strProto = newBuiltinObj(objProto);
  numProto = newBuiltinObj(objProto);
  boolProto = newBuiltinObj(objProto);
  attachNative<JSPrimBox, NK_PRIM_BOX>(numProto, JSPrimBox{fromNum(0.0)});
  attachNative<JSPrimBox, NK_PRIM_BOX>(boolProto, JSPrimBox{JS_FALSE});
  attachNative<JSPrimBox, NK_PRIM_BOX>(strProto, JSPrimBox{fromPtr(TAG_STR, emptyStr)});
  setBuiltinProp(strProto, propLength, fromNum(0.0));
  propMeta[strProto][propLength] = PropMeta{false, false, false};
  fnProto = newBuiltinObj(objProto);
  asyncFnProto = newBuiltinObj(fnProto);
  genFnProto = newBuiltinObj(fnProto);
  asyncGenFnProto = newBuiltinObj(fnProto);
  intlNumProto = newBuiltinObj(objProto);
  intlDtProto = newBuiltinObj(objProto);
  intlColProto = newBuiltinObj(objProto);
  intlPlurProto = newBuiltinObj(objProto);
  intlListProto = newBuiltinObj(objProto);
  intlRtfProto = newBuiltinObj(objProto);
  intlSegProto = newBuiltinObj(objProto);
  intlDispProto = newBuiltinObj(objProto);
  intlDurProto = newBuiltinObj(objProto);
  intlLocaleProto = newBuiltinObj(objProto);
  mapProto = newBuiltinObj(objProto);
  setProto = newBuiltinObj(objProto);
  reProto = newBuiltinObj(objProto);
  promiseProto = newBuiltinObj(objProto);
  iterProto = newBuiltinObj(objProto);
  genProto = newBuiltinObj(iterProto);
  asyncIterProto = newBuiltinObj(objProto);
  asyncGenProto = newBuiltinObj(asyncIterProto);
  symProto = newBuiltinObj(objProto);
  bigIntProto = newBuiltinObj(objProto);
  weakMapProto = newBuiltinObj(objProto);
  weakSetProto = newBuiltinObj(objProto);
  weakRefProto = newBuiltinObj(objProto);
  finRegProto = newBuiltinObj(objProto);
  abProto = newBuiltinObj(objProto);
  dvProto = newBuiltinObj(objProto);
  errorProto = newBuiltinObj(objProto);
  typeErrorProto = newBuiltinObj(errorProto);
  rangeErrorProto = newBuiltinObj(errorProto);
  refErrorProto = newBuiltinObj(errorProto);
  syntaxErrorProto = newBuiltinObj(errorProto);
  uriErrorProto = newBuiltinObj(errorProto);
  evalErrorProto = newBuiltinObj(errorProto);
  aggErrorProto = newBuiltinObj(errorProto);
  suppressedErrorProto = newBuiltinObj(errorProto);
  domExceptionProto = newBuiltinObj(errorProto);
  dispStackProto = newBuiltinObj(objProto);
  asyncDispStackProto = newBuiltinObj(objProto);
  eventEmitterProto = enableNodeHostAPIs ? newBuiltinObj(objProto) : nullptr;
  eventProto = newBuiltinObj(objProto);
  customEventProto = newBuiltinObj(eventProto);
  eventTargetProto = newBuiltinObj(objProto);
  abortSignalProto = newBuiltinObj(eventTargetProto);
  abortCtrlProto = newBuiltinObj(objProto);
  hashProto = enableNodeHostAPIs ? newBuiltinObj(objProto) : nullptr;
  hmacProto = enableNodeHostAPIs ? newBuiltinObj(objProto) : nullptr;
  dateProto = newBuiltinObj(objProto);
  urlProto = newBuiltinObj(objProto);
  urlParamsProto = newBuiltinObj(objProto);
  textEncoderProto = newBuiltinObj(objProto);
  textDecoderProto = newBuiltinObj(objProto);

  // Well-known symbols
  if (first) {
    symIterator = newSymbol("Symbol.iterator", true);
    symAsyncIterator = newSymbol("Symbol.asyncIterator", true);
    symToPrimitive = newSymbol("Symbol.toPrimitive", true);
    symToStringTag = newSymbol("Symbol.toStringTag", true);
    symDispose = newSymbol("Symbol.dispose", true);
    symAsyncDispose = newSymbol("Symbol.asyncDispose", true);
    symHasInstance = newSymbol("Symbol.hasInstance", true);
    symIsConcatSpreadable = newSymbol("Symbol.isConcatSpreadable", true);
    symSpecies = newSymbol("Symbol.species", true);
    symMatch = newSymbol("Symbol.match", true);
    symMatchAll = newSymbol("Symbol.matchAll", true);
    symReplace = newSymbol("Symbol.replace", true);
    symSearch = newSymbol("Symbol.search", true);
    symSplit = newSymbol("Symbol.split", true);
    symUnscopables = newSymbol("Symbol.unscopables", true);
  }
  propSymIterator = symbols[symIterator].propId;
  propSymAsyncIterator = symbols[symAsyncIterator].propId;
  propSymToPrimitive = symbols[symToPrimitive].propId;
  propSymToStringTag = symbols[symToStringTag].propId;
  propSymDispose = symbols[symDispose].propId;
  propSymAsyncDispose = symbols[symAsyncDispose].propId;
  propSymHasInstance = symbols[symHasInstance].propId;
  propSymIsConcatSpreadable = symbols[symIsConcatSpreadable].propId;
  propSymSpecies = symbols[symSpecies].propId;
  propSymMatch = symbols[symMatch].propId;
  propSymMatchAll = symbols[symMatchAll].propId;
  propSymReplace = symbols[symReplace].propId;
  propSymSearch = symbols[symSearch].propId;
  propSymSplit = symbols[symSplit].propId;
  propSymUnscopables = symbols[symUnscopables].propId;

  auto mkNamed = [&](JSNativeFn fn, const char* name, int8_t len = 0) {
    JSClosure* cl = newClosure(nullptr, fn);
    cl->nativeName = name;
    cl->nativeLen = len;
    return fromPtr(TAG_FUNC, cl);
  };
  auto addMethod = [&](JSObject* o, const char* name, JSNativeFn fn, int8_t len = 0) { addBuiltinMethodH(this, o, name, fn, len); };
  auto addMethods = [&](JSObject* o, std::initializer_list<BuiltinMethodSpec> ms) { addBuiltinMethodsH(this, o, ms); };
  auto mkCtor = [&](const char* name, JSNativeFn fn, JSObject* protoObj) { return mkBuiltinCtorH(this, name, fn, protoObj); };
  auto defBuiltAcc = [&](JSObject* o, const char* name, JSNativeFn fn, bool isSet) { defBuiltinAccH(this, o, name, fn, isSet); };
  auto addAccs = [&](JSObject* o, std::initializer_list<BuiltinAccSpec> as) { addBuiltinAccsH(this, o, as); };

  addMethods(objProto, {{"hasOwnProperty", natObjHasOwn, 1},
                        {"propertyIsEnumerable", natObjPropIsEnum, 1},
                        {"isPrototypeOf", natObjIsPrototypeOf, 1},
                        {"__defineGetter__", natObjDefineGetter, 2},
                        {"__defineSetter__", natObjDefineSetter, 2},
                        {"__lookupGetter__", natObjLookupGetter, 1},
                        {"__lookupSetter__", natObjLookupSetter, 1},
                        {"valueOf", natObjValueOf},
                        {"toLocaleString", natObjToLocaleString},
                        {"toString", natObjToString}});
  addAccs(objProto, {{"__proto__", natObjGetProtoAcc, natObjSetProtoAcc}});
  propValueOf = internProp("valueOf");
  propToString = internProp("toString");
  if (first)
    valObjToStr = fromPtr(TAG_STR, newString("[object Object]", true));
  objProtoDefValOf = getObjProp(objProto, propValueOf);
  objProtoDefToStr = getObjProp(objProto, propToString);
  objProto->flags |= OBJ_HAS_META;
  ObjSlabPool::markSlow(objProto);
  propMeta[objProto][propProto] = PropMeta{true, false, true};
  addMethods(fnProto, {{"call", natFnCall, 1}, {"apply", natFnApply, 2}, {"bind", natFnBind, 1}});
  propApply = internProp("apply");
  fnFnApply = getObjProp(fnProto, propApply);
  propCall = internProp("call");
  fnFnCall = getObjProp(fnProto, propCall);
  setBuiltinProp(fnProto, propName, fromPtr(TAG_STR, newString("", !curRealm)));
  setBuiltinProp(fnProto, propLength, fromNum(0.0));
  fnHasInstance = mkNamed(natFnHasInstance, "[Symbol.hasInstance]", 1);
  setBuiltinProp(fnProto, propSymHasInstance, fnHasInstance);
  if (first) {
    customHasInstance = false;
    propCallee = internProp("callee");
    valTypeUndef = fromPtr(TAG_STR, internLitStr("undefined"));
    valTypeBool = fromPtr(TAG_STR, internLitStr("boolean"));
    valTypeNum = fromPtr(TAG_STR, internLitStr("number"));
    valTypeStr = fromPtr(TAG_STR, internLitStr("string"));
    valTypeObj = fromPtr(TAG_STR, internLitStr("object"));
    valTypeFunc = fromPtr(TAG_STR, internLitStr("function"));
    valTypeSym = fromPtr(TAG_STR, internLitStr("symbol"));
    valTypeBigint = fromPtr(TAG_STR, internLitStr("bigint"));
  }
  for (u32 i = 0; i < countof(idxPids); i++)
    idxPids[i] = internProp(std::to_string(i));
  {
    JSClosure* tc = newClosure(nullptr, natThrowTypeError);
    tc->nativeName = "";
    throwTypeErrorFn = fromPtr(TAG_FUNC, tc);
    u32 pidCaller = internProp("caller"), pidArgs = internProp("arguments");
    defineAccessor(fnProto, pidCaller, throwTypeErrorFn, false);
    defineAccessor(fnProto, pidCaller, throwTypeErrorFn, true);
    defineAccessor(fnProto, pidArgs, throwTypeErrorFn, false);
    if (propCallee >= pidHasAccessor.size())
      pidHasAccessor.resize(propCallee + 1, 0);
    pidHasAccessor[propCallee] = 1;
    defineAccessor(fnProto, pidArgs, throwTypeErrorFn, true);
    propMeta[fnProto][pidCaller] = PropMeta{false, false, true};
    propMeta[fnProto][pidArgs] = PropMeta{false, false, true};
    markPidRO(pidCaller);
    markPidRO(pidArgs);
  }
  fnProto->flags |= OBJ_HAS_META;
  ObjSlabPool::markSlow(fnProto);
  propMeta[fnProto][propName] = PropMeta{false, false, true};
  propMeta[fnProto][propLength] = PropMeta{false, false, true};
  propMeta[fnProto][propSymHasInstance] = PropMeta{false, false, false};
  markPidRO(propName);
  markPidRO(propLength);
  markPidRO(propSymHasInstance);

  addMethods(arrProto, {{"push", natArrPush, 1},
                        {"toString", natArrToString, 0},
                        {"pop", natArrPop, 0},
                        {"shift", natArrShift, 0},
                        {"unshift", natArrUnshift, 1},
                        {"fill", natArrFill, 1},
                        {"slice", natArrSlice, 2},
                        {"join", natArrJoin, 1},
                        {"sort", natArrSort, 1},
                        {"map", natArrMap, 1},
                        {"filter", natArrFilter, 1},
                        {"reduce", natArrReduce, 1},
                        {"reduceRight", natArrReduceRight, 1},
                        {"forEach", natArrForEach, 1},
                        {"indexOf", natArrIndexOf, 1},
                        {"lastIndexOf", natArrLastIndexOf, 1},
                        {"toLocaleString", natSeqToLocaleString<false>, 0},
                        {"includes", natArrIncludes, 1},
                        {"reverse", natArrReverse, 0},
                        {"concat", natArrConcat, 1},
                        {"at", natArrAt, 1},
                        {"flat", natArrFlat, 0},
                        {"flatMap", natArrFlatMap, 1},
                        {"findLast", natSeqPred<false, 5>, 1},
                        {"findLastIndex", natSeqPred<false, 6>, 1},
                        {"toSorted", natArrToSorted, 1},
                        {"toReversed", natArrToReversed, 0},
                        {"splice", natArrSplice, 2},
                        {"toSpliced", natArrToSpliced, 2},
                        {"with", natArrWith, 2},
                        {"copyWithin", natArrCopyWithin, 2},
                        {"find", natSeqPred<false, 3>, 1},
                        {"findIndex", natSeqPred<false, 4>, 1},
                        {"some", natSeqPred<false, 2>, 1},
                        {"every", natSeqPred<false, 1>, 1},
                        {"values", natArrIter, 0},
                        {"keys", natArrKeys, 0},
                        {"entries", natArrEntries, 0}});
  fnArrPush = getObjProp(arrProto, propPush);
  fnArrPop = getObjProp(arrProto, propPop);
  fnArrForEach = getObjProp(arrProto, propForEach);
  fnArrMap = getObjProp(arrProto, internProp("map"));
  fnArrFilter = getObjProp(arrProto, internProp("filter"));
  fnArrReduce = getObjProp(arrProto, internProp("reduce"));
  fnArrSome = getObjProp(arrProto, internProp("some"));
  fnArrEvery = getObjProp(arrProto, internProp("every"));
  fnArrFind = getObjProp(arrProto, internProp("find"));
  fnArrFindIndex = getObjProp(arrProto, internProp("findIndex"));
  fnArrIter = getObjProp(arrProto, internProp("values"));
  setBuiltinProp(arrProto, propSymIterator, fnArrIter);

  addMethods(taProto, {{"fill", natTaFill, 1},
                       {"subarray", natTaSubarray, 2},
                       {"slice", natTaSlice, 2},
                       {"set", natTaSet, 1},
                       {"at", natTaAt, 1},
                       {"indexOf", natTaIndexOf, 1},
                       {"lastIndexOf", natTaLike<natArrLastIndexOf>, 1},
                       {"includes", natTaIncludes, 1},
                       {"join", natTaJoin, 1},
                       {"toLocaleString", natSeqToLocaleString<true>},
                       {"reverse", natTaReverse},
                       {"copyWithin", natTaCopyWithin, 2},
                       {"sort", natTaSort, 1},
                       {"toSorted", natTaToSorted, 1},
                       {"toReversed", natTaToReversed},
                       {"with", natTaWith, 2},
                       {"map", natTaMap, 1},
                       {"filter", natTaFilter, 1},
                       {"reduce", natTaReduce, 1},
                       {"reduceRight", natTaReduceRight, 1},
                       {"forEach", natSeqPred<true, 0>, 1},
                       {"every", natSeqPred<true, 1>, 1},
                       {"some", natSeqPred<true, 2>, 1},
                       {"find", natSeqPred<true, 3>, 1},
                       {"findIndex", natSeqPred<true, 4>, 1},
                       {"findLast", natSeqPred<true, 5>, 1},
                       {"findLastIndex", natSeqPred<true, 6>, 1},
                       {"values", natTaIter},
                       {"keys", natTaLike<natArrKeys>},
                       {"entries", natTaLike<natArrEntries>}});
  setBuiltinProp(taProto, internProp("toString"), getObjProp(arrProto, internProp("toString")));
  defineBuiltinAccH(this, taProto, propBuffer, natTaBuffer, false);
  defineBuiltinAccH(this, taProto, propByteLength, natTaByteLength, false);
  defineBuiltinAccH(this, taProto, propByteOffset, natTaByteOffset, false);
  defineBuiltinAccH(this, taProto, propLength, natTaLength, false);
  defineBuiltinAccH(this, taProto, propSymToStringTag, natTaToStringTag, false);
  setBuiltinProp(taProto, propSymIterator, getObjProp(taProto, internProp("values")));

  addMethods(u8Proto, {{"toBase64", natUint8ToBase64},
                       {"setFromBase64", natUint8SetFromBase64, 1},
                       {"toHex", natUint8ToHex},
                       {"setFromHex", natUint8SetFromHex, 1}});

  JSObject* arrUnsc = newBuiltinObj(nullptr, false);
  for (const char* uk : {"at", "copyWithin", "entries", "fill", "find", "findIndex", "findLast", "findLastIndex", "flat", "flatMap", "includes", "keys", "toReversed", "toSorted", "toSpliced", "values"})
    setBuiltinProp(arrUnsc, internProp(uk), JS_TRUE);
  setBuiltinProp(arrProto, propSymUnscopables, fromPtr(TAG_OBJ, arrUnsc));
  arrProto->flags |= OBJ_HAS_META;
  ObjSlabPool::markSlow(arrProto);
  propMeta[arrProto][propSymUnscopables] = PropMeta{false, false, true};
  markPidRO(propSymUnscopables);

  addMethods(strProto, {{"charCodeAt", natStrCharCodeAt, 1},
                        {"codePointAt", natStrCodePointAt, 1},
                        {"charAt", natStrCharAt, 1},
                        {"at", natStrAt, 1},
                        {"slice", natStrSlice, 2},
                        {"substring", natStrSubstring, 2},
                        {"indexOf", natStrIndexOf, 1},
                        {"lastIndexOf", natStrLastIndexOf, 1},
                        {"concat", natStrConcat, 1},
                        {"substr", natStrSubstr, 2},
                        {"anchor", natStrHtml<0>, 1},
                        {"big", natStrHtml<1>, 0},
                        {"blink", natStrHtml<2>, 0},
                        {"bold", natStrHtml<3>, 0},
                        {"fixed", natStrHtml<4>, 0},
                        {"fontcolor", natStrHtml<5>, 1},
                        {"fontsize", natStrHtml<6>, 1},
                        {"italics", natStrHtml<7>, 0},
                        {"link", natStrHtml<8>, 1},
                        {"small", natStrHtml<9>, 0},
                        {"strike", natStrHtml<10>, 0},
                        {"sub", natStrHtml<11>, 0},
                        {"sup", natStrHtml<12>, 0},
                        {"toLocaleLowerCase", natStrCase<false, true>, 0},
                        {"toLocaleUpperCase", natStrCase<true, true>, 0},
                        {"split", natStrSplit, 2},
                        {"repeat", natStrRepeat, 1},
                        {"toUpperCase", natStrCase<true, false>, 0},
                        {"toLowerCase", natStrCase<false, false>, 0},
                        {"trim", natStrTrimEnds<true, true>, 0},
                        {"trimStart", natStrTrimEnds<true, false>, 0},
                        {"trimEnd", natStrTrimEnds<false, true>, 0},
                        {"startsWith", natStrStartsWith, 1},
                        {"endsWith", natStrEndsWith, 1},
                        {"includes", natStrIncludes, 1},
                        {"padStart", natStrPad<true>, 1},
                        {"padEnd", natStrPad<false>, 1},
                        {"match", natStrMatch, 1},
                        {"matchAll", natStrMatchAll, 1},
                        {"replace", natStrReplace, 2},
                        {"replaceAll", natStrReplaceAll, 2},
                        {"search", natStrSearch, 1},
                        {"isWellFormed", natStrIsWellFormed, 0},
                        {"toWellFormed", natStrToWellFormed, 0},
                        {"localeCompare", natStrLocaleCompare, 1},
                        {"normalize", natStrNormalize, 0},
                        {"valueOf", natStrValueOf, 0},
                        {"toString", natStrValueOf, 0}});
  fnStrCharCodeAt = getObjProp(strProto, propCharCodeAt);
  fnStrCharAt = getObjProp(strProto, propCharAt);
  fnStrIndexOf = getObjProp(strProto, propIndexOf);
  fnStrSlice = getObjProp(strProto, propSlice);
  fnStrSubstring = getObjProp(strProto, propSubstring);
  fnStrReplace = getObjProp(strProto, propReplace);
  for (const auto& [old, name] : {std::pair{"trimLeft", "trimStart"}, std::pair{"trimRight", "trimEnd"}})
    setBuiltinProp(strProto, internProp(old), getObjProp(strProto, internProp(name)));
  setBuiltinProp(strProto, propSymIterator, mkNamed(natStrIter, "[Symbol.iterator]"));

  addMethods(numProto, {{"toFixed", natNumToFixed, 1},
                        {"toExponential", natNumToExponential, 1},
                        {"toPrecision", natNumToPrecision, 1},
                        {"toString", natNumToString, 1},
                        {"toLocaleString", natNumToLocaleString},
                        {"valueOf", natNumValueOf}});
  addMethods(boolProto, {{"valueOf", natBoolValueOf}, {"toString", natBoolToString}});

  addMethods(mapProto, {{"set", natMapSet, 2},
                        {"get", natMapGet, 1},
                        {"has", natMapHas, 1},
                        {"delete", natMapDelete, 1},
                        {"clear", natMapClear},
                        {"forEach", natMapForEach, 1},
                        {"entries", natMapEntries},
                        {"keys", natMapKeys},
                        {"values", natMapValues},
                        {"getOrInsert", natMapGetOrInsert, 2},
                        {"getOrInsertComputed", natMapGetOrInsertComputed, 2}});
  fnMapSet = getObjProp(mapProto, propSet);
  fnMapGet = getObjProp(mapProto, propGet);
  fnMapHas = getObjProp(mapProto, propHas);
  defBuiltAcc(mapProto, "size", natMapSize, false);
  // ES2015 §23.1.3.12: Map.prototype[@@iterator] === Map.prototype.entries
  setBuiltinProp(mapProto, propSymIterator, getObjProp(mapProto, internProp("entries")));
  setBuiltinProp(mapProto, propSymToStringTag, fromPtr(TAG_STR, newString("Map", !curRealm)));

  addMethods(setProto, {{"add", natSetAdd, 1},
                        {"has", natSetHas, 1},
                        {"delete", natSetDelete, 1},
                        {"clear", natSetClear},
                        {"forEach", natSetForEach, 1},
                        {"values", natSetValues},
                        {"entries", natSetEntries},
                        {"union", natSetUnion, 1},
                        {"intersection", natSetIntersection, 1},
                        {"difference", natSetDifference, 1},
                        {"symmetricDifference", natSetSymmetricDifference, 1},
                        {"isSubsetOf", natSetIsSubsetOf, 1},
                        {"isSupersetOf", natSetIsSupersetOf, 1},
                        {"isDisjointFrom", natSetIsDisjointFrom, 1}});
  fnSetHas = getObjProp(setProto, propHas);
  defBuiltAcc(setProto, "size", natSetSize, false);
  // ES2015 §23.2.3.8 & §23.2.3.11: Set.prototype.keys === Set.prototype[@@iterator] === Set.prototype.values
  JSVal setValuesFn = getObjProp(setProto, internProp("values"));
  setBuiltinProp(setProto, internProp("keys"), setValuesFn);
  setBuiltinProp(setProto, propSymIterator, setValuesFn);
  setBuiltinProp(setProto, propSymToStringTag, fromPtr(TAG_STR, newString("Set", !curRealm)));

  addMethods(reProto, {{"test", natReTest, 1}, {"exec", natReExec, 1}, {"compile", natReCompile, 2}, {"toString", natReToString, 0}});
  fnReTest = getObjProp(reProto, propTest);
  fnReExec = getObjProp(reProto, propExec);
  addAccs(reProto, {{"source", natReGetSource, nullptr},
                    {"flags", natReGetFlags, nullptr},
                    {"global", natReFlag<&JSRegExp::global>, nullptr},
                    {"ignoreCase", natReFlag<&JSRegExp::icase>, nullptr},
                    {"multiline", natReFlag<&JSRegExp::multiline>, nullptr},
                    {"dotAll", natReFlag<&JSRegExp::dotAll>, nullptr},
                    {"sticky", natReFlag<&JSRegExp::sticky>, nullptr},
                    {"hasIndices", natReFlag<&JSRegExp::hasIndices>, nullptr},
                    {"unicode", natReFlag<&JSRegExp::unicode>, nullptr},
                    {"unicodeSets", natReFlag<&JSRegExp::unicodeSets>, nullptr}});
  setBuiltinProp(reProto, propSymMatch, mkNamed(natReSymMatch, "[Symbol.match]", 1));
  setBuiltinProp(reProto, propSymMatchAll, mkNamed(natReSymMatchAll, "[Symbol.matchAll]", 1));
  setBuiltinProp(reProto, propSymReplace, mkNamed(natReSymReplace, "[Symbol.replace]", 2));
  setBuiltinProp(reProto, propSymSearch, mkNamed(natReSymSearch, "[Symbol.search]", 1));
  setBuiltinProp(reProto, propSymSplit, mkNamed(natReSymSplit, "[Symbol.split]", 2));

  addMethods(promiseProto, {{"then", natPromiseThen, 2}, {"catch", natPromiseCatch, 1}, {"finally", natPromiseFinally, 1}});
  setBuiltinProp(promiseProto, propSymToStringTag, fromPtr(TAG_STR, newString("Promise", !curRealm)));

  addMethods(iterProto, {{"map", natIterMap, 1},
                         {"filter", natIterFilter, 1},
                         {"take", natIterTake, 1},
                         {"drop", natIterDrop, 1},
                         {"flatMap", natIterFlatMap, 1},
                         {"reduce", natIterReduce, 1},
                         {"toArray", natIterToArray, 0},
                         {"forEach", natIterForEach, 1},
                         {"some", natIterSome, 1},
                         {"every", natIterEvery, 1},
                         {"find", natIterFind, 1}});
  JSClosure* selfIterCl = newClosure(nullptr, natSelfIter);
  selfIterCl->nativeName = "[Symbol.iterator]";
  selfIterCl->nativeLen = 0;
  setBuiltinProp(iterProto, propSymIterator, fromPtr(TAG_FUNC, selfIterCl));
  iterProto->flags |= OBJ_HAS_META;
  ObjSlabPool::markSlow(iterProto);
  propMeta[iterProto][propSymIterator] = PropMeta{true, false, true};
  for (const bool isSet : {false, true}) {
    JSClosure* cl = newClosure(nullptr, isSet ? natIterTagSet : natIterTagGet);
    cl->nativeName = isSet ? "set [Symbol.toStringTag]" : "get [Symbol.toStringTag]";
    cl->nativeLen = isSet;
    defineAccessor(iterProto, propSymToStringTag, fromPtr(TAG_FUNC, cl), isSet);
  }
  propMeta[iterProto][propSymToStringTag] = PropMeta{false, false, true};
  iterHelperProto = newBuiltinObj(iterProto);
  setBuiltinProp(iterHelperProto, propSymToStringTag, fromPtr(TAG_STR, newString("Iterator Helper", !curRealm)));
  addMethods(iterHelperProto, {{"next", natIterHelperNext}, {"return", natIterHelperReturn}});
  iterWrapProto = newBuiltinObj(iterProto);
  addMethods(iterWrapProto, {{"next", natIterWrapNext}, {"return", natIterWrapReturn}});
  reStrIterProto = newBuiltinObj(iterProto);
  addMethod(reStrIterProto, "next", natReStrIterNext);
  setBuiltinProp(reStrIterProto, propSymToStringTag, fromPtr(TAG_STR, newString("RegExp String Iterator", !curRealm)));
  setBuiltinProp(iterProto, propSymDispose, mkNamed(natIterDispose, "[Symbol.dispose]"));
  arrIterProto = newBuiltinObj(iterProto);
  addMethod(arrIterProto, "next", natSeqIterNext<SIK_ARRAY>);
  setBuiltinProp(arrIterProto, propSymToStringTag, fromPtr(TAG_STR, newString("Array Iterator", !curRealm)));
  intlSegmentsProto = newBuiltinObj(objProto);
  addMethod(intlSegmentsProto, "containing", natIntlSegmentsContaining, 1);
  setBuiltinProp(intlSegmentsProto, propSymIterator, mkNamed(natIntlSegmentsIter, "[Symbol.iterator]"));
  intlSegIterProto = newBuiltinObj(iterProto);
  addMethod(intlSegIterProto, "next", natIntlSegIterNext);
  setBuiltinProp(intlSegIterProto, propSymToStringTag, fromPtr(TAG_STR, newString("Segmenter String Iterator", !curRealm)));
  strIterProto = newBuiltinObj(iterProto);
  addMethod(strIterProto, "next", natSeqIterNext<SIK_STRING>);
  setBuiltinProp(strIterProto, propSymToStringTag, fromPtr(TAG_STR, newString("String Iterator", !curRealm)));
  mapIterProto = newBuiltinObj(iterProto);
  addMethod(mapIterProto, "next", natSeqIterNext<SIK_MAP>);
  setBuiltinProp(mapIterProto, propSymToStringTag, fromPtr(TAG_STR, newString("Map Iterator", !curRealm)));
  setIterProto = newBuiltinObj(iterProto);
  addMethod(setIterProto, "next", natSeqIterNext<SIK_SET>);
  setBuiltinProp(setIterProto, propSymToStringTag, fromPtr(TAG_STR, newString("Set Iterator", !curRealm)));
  paramsIterProto = newBuiltinObj(iterProto);
  addMethod(paramsIterProto, "next", natSeqIterNext<SIK_PARAMS>);
  setBuiltinProp(paramsIterProto, propSymToStringTag, fromPtr(TAG_STR, newString("URLSearchParams Iterator", !curRealm)));

  addMethods(genProto, {{"next", natGenResume<RESUME_NEXT>, 1}, {"return", natGenResume<RESUME_RETURN>, 1}, {"throw", natGenResume<RESUME_THROW>, 1}});
  fnGenNext = getObjProp(genProto, propNext);
  setBuiltinProp(genProto, propSymToStringTag, fromPtr(TAG_STR, newString("Generator", !curRealm)));

  setBuiltinProp(asyncIterProto, propSymAsyncIterator, mkNamed(natSelfIter, "[Symbol.asyncIterator]"));
  setBuiltinProp(asyncIterProto, propSymAsyncDispose, mkNamed(natAsyncIterDispose, "[Symbol.asyncDispose]"));
  addMethods(asyncGenProto, {{"next", natAsyncGenResume<RESUME_NEXT>, 1}, {"return", natAsyncGenResume<RESUME_RETURN>, 1}, {"throw", natAsyncGenResume<RESUME_THROW>, 1}});
  setBuiltinProp(asyncGenProto, propSymToStringTag, fromPtr(TAG_STR, newString("AsyncGenerator", !curRealm)));

  addMethod(errorProto, "toString", natErrorToString);
  for (JSObject* p : {errorProto, typeErrorProto, rangeErrorProto, refErrorProto, syntaxErrorProto, uriErrorProto, evalErrorProto, aggErrorProto, suppressedErrorProto})
    setBuiltinProp(p, propMessage, fromPtr(TAG_STR, newString("", !curRealm)));
  struct ErrName {
    JSObject* p;
    const char* n;
  };
  for (const auto& e : std::initializer_list<ErrName>{{errorProto, "Error"},
                                                      {typeErrorProto, "TypeError"},
                                                      {rangeErrorProto, "RangeError"},
                                                      {refErrorProto, "ReferenceError"},
                                                      {syntaxErrorProto, "SyntaxError"},
                                                      {uriErrorProto, "URIError"},
                                                      {evalErrorProto, "EvalError"},
                                                      {aggErrorProto, "AggregateError"},
                                                      {suppressedErrorProto, "SuppressedError"},
                                                      {domExceptionProto, "DOMException"}})
    setBuiltinProp(e.p, propName, fromPtr(TAG_STR, newString(e.n, !curRealm)));

  addMethod(weakRefProto, "deref", natWeakRefDeref);
  addMethods(finRegProto, {{"register", natFinRegRegister, 2}, {"unregister", natFinRegUnregister, 1}});

  if (enableNodeHostAPIs)
    addMethods(eventEmitterProto, {{"on", natEeOn},
                                   {"addListener", natEeOn},
                                   {"once", natEeOnce},
                                   {"off", natEeOff},
                                   {"removeListener", natEeOff},
                                   {"emit", natEeEmit},
                                   {"removeAllListeners", natEeRemoveAll},
                                   {"listenerCount", natEeListenerCount},
                                   {"eventNames", natEeEventNames}});

  addMethods(eventProto, {{"preventDefault", natEventPreventDefault},
                          {"stopPropagation", natEventStopProp},
                          {"stopImmediatePropagation", natEventStopImm}});
  addMethods(eventTargetProto, {{"addEventListener", natEtAddListener, 2},
                                {"removeEventListener", natEtRemoveListener, 2},
                                {"dispatchEvent", natEtDispatchEvent, 1}});

  addAccs(abortSignalProto, {{"aborted", natAbortSignalAborted, nullptr},
                             {"reason", natAbortSignalReason, nullptr},
                             {"onabort", natAbortSignalGetOnAbort, natAbortSignalSetOnAbort}});
  addMethod(abortSignalProto, "throwIfAborted", natAbortSignalThrowIfAborted);
  addMethod(abortCtrlProto, "abort", natAbortCtrlAbort);

  addMethods(dateProto, {{"getTime", natDateGetTime},
                         {"valueOf", natDateGetTime},
                         {"setTime", natDateSetTime, 1},
                         {"getUTCFullYear", natDateGetField<true, 0>},
                         {"getUTCMonth", natDateGetField<true, 1>},
                         {"getUTCDate", natDateGetField<true, 2>},
                         {"getUTCDay", natDateGetField<true, 3>},
                         {"getUTCHours", natDateGetField<true, 4>},
                         {"getUTCMinutes", natDateGetField<true, 5>},
                         {"getUTCSeconds", natDateGetField<true, 6>},
                         {"getUTCMilliseconds", natDateGetField<true, 7>},
                         {"getFullYear", natDateGetField<false, 0>},
                         {"getMonth", natDateGetField<false, 1>},
                         {"getDate", natDateGetField<false, 2>},
                         {"getDay", natDateGetField<false, 3>},
                         {"getHours", natDateGetField<false, 4>},
                         {"getMinutes", natDateGetField<false, 5>},
                         {"getSeconds", natDateGetField<false, 6>},
                         {"getMilliseconds", natDateGetField<false, 7>},
                         {"getTimezoneOffset", natDateGetTzOffset},
                         {"setFullYear", natDateSetField<false, 0>, 3},
                         {"setUTCFullYear", natDateSetField<true, 0>, 3},
                         {"setMonth", natDateSetField<false, 1>, 2},
                         {"setUTCMonth", natDateSetField<true, 1>, 2},
                         {"setDate", natDateSetField<false, 2>, 1},
                         {"setUTCDate", natDateSetField<true, 2>, 1},
                         {"setHours", natDateSetField<false, 3>, 4},
                         {"setUTCHours", natDateSetField<true, 3>, 4},
                         {"setMinutes", natDateSetField<false, 4>, 3},
                         {"setUTCMinutes", natDateSetField<true, 4>, 3},
                         {"setSeconds", natDateSetField<false, 5>, 2},
                         {"setUTCSeconds", natDateSetField<true, 5>, 2},
                         {"setMilliseconds", natDateSetField<false, 6>, 1},
                         {"setUTCMilliseconds", natDateSetField<true, 6>, 1},
                         {"getYear", natDateGetYear, 0},
                         {"setYear", natDateSetYear, 1},
                         {"toTemporalInstant", natDateToTemporalInstant},
                         {"toISOString", natDateToISOString},
                         {"toJSON", natDateToJSON, 1},
                         {"toUTCString", natDateToUTCString},
                         {"toDateString", natDateToString<1>},
                         {"toTimeString", natDateToString<2>},
                         {"toLocaleString", natDateToLocale<0>},
                         {"toLocaleDateString", natDateToLocale<1>},
                         {"toLocaleTimeString", natDateToLocale<2>},
                         {"toString", natDateToString<3>}});
  setBuiltinProp(dateProto, internProp("toGMTString"), getObjProp(dateProto, internProp("toUTCString")));

  defBuiltAcc(intlNumProto, "format", natIntlNumGetFormat, false);
  addMethods(intlNumProto, {{"formatToParts", natIntlNumFormatToParts, 1}, {"formatRange", natIntlNumFormatRange, 2}, {"formatRangeToParts", natIntlNumFormatRangeToParts, 2}, {"resolvedOptions", natIntlNumResolved}});
  setBuiltinProp(intlNumProto, propSymToStringTag, fromPtr(TAG_STR, newString("Intl.NumberFormat", !curRealm)));

  defBuiltAcc(intlDtProto, "format", natIntlDtGetFormat, false);
  addMethod(intlDtProto, "resolvedOptions", natIntlDtResolved);
  addMethod(intlDtProto, "formatToParts", natIntlDtFormatToParts, 1);
  addMethod(intlDtProto, "formatRange", natIntlDtFormatRange, 2);
  addMethod(intlDtProto, "formatRangeToParts", natIntlDtFormatRangeToParts, 2);
  setBuiltinProp(intlDtProto, propSymToStringTag, fromPtr(TAG_STR, newString("Intl.DateTimeFormat", !curRealm)));

  defBuiltAcc(intlColProto, "compare", natIntlColGetCompare, false);
  addMethod(intlColProto, "resolvedOptions", natIntlColResolved);
  setBuiltinProp(intlColProto, propSymToStringTag, fromPtr(TAG_STR, newString("Intl.Collator", !curRealm)));

  addMethods(intlPlurProto, {{"select", natIntlPluralSelect, 1}, {"selectRange", natIntlPluralSelectRange, 2}, {"resolvedOptions", natIntlPluralResolved}});
  setBuiltinProp(intlPlurProto, propSymToStringTag, fromPtr(TAG_STR, newString("Intl.PluralRules", !curRealm)));

  addMethods(intlListProto, {{"format", natIntlListFormat, 1},
                             {"formatToParts", natIntlListFormatToParts, 1},
                             {"resolvedOptions", natIntlListResolved}});
  setBuiltinProp(intlListProto, propSymToStringTag, fromPtr(TAG_STR, newString("Intl.ListFormat", !curRealm)));

  addMethods(intlRtfProto, {{"format", natIntlRtfFormat, 2},
                            {"formatToParts", natIntlRtfFormatToParts, 2},
                            {"resolvedOptions", natIntlRtfResolved}});
  setBuiltinProp(intlRtfProto, propSymToStringTag, fromPtr(TAG_STR, newString("Intl.RelativeTimeFormat", !curRealm)));

  addMethods(intlSegProto, {{"segment", natIntlSegSegment, 1}, {"resolvedOptions", natIntlSegResolved}});
  setBuiltinProp(intlSegProto, propSymToStringTag, fromPtr(TAG_STR, newString("Intl.Segmenter", !curRealm)));
  addMethods(intlDispProto, {{"of", natIntlDispOf, 1}, {"resolvedOptions", natIntlDispResolved}});
  setBuiltinProp(intlDispProto, propSymToStringTag, fromPtr(TAG_STR, newString("Intl.DisplayNames", !curRealm)));
  addMethods(intlDurProto, {{"format", natIntlDurFormat, 1}, {"formatToParts", natIntlDurFormatToParts, 1}, {"resolvedOptions", natIntlDurResolved}});
  setBuiltinProp(intlDurProto, propSymToStringTag, fromPtr(TAG_STR, newString("Intl.DurationFormat", !curRealm)));

  defBuiltAcc(intlLocaleProto, "baseName", natIntlLocaleBaseName, false);
  defBuiltAcc(intlLocaleProto, "language", natIntlLocaleLanguage, false);
  defBuiltAcc(intlLocaleProto, "script", natIntlLocaleScript, false);
  defBuiltAcc(intlLocaleProto, "region", natIntlLocaleRegion, false);
  defBuiltAcc(intlLocaleProto, "variants", natIntlLocaleVariants, false);
  defBuiltAcc(intlLocaleProto, "calendar", natIntlLocaleCalendar, false);
  defBuiltAcc(intlLocaleProto, "firstDayOfWeek", natIntlLocaleFirstDay, false);
  defBuiltAcc(intlLocaleProto, "collation", natIntlLocaleCollation, false);
  defBuiltAcc(intlLocaleProto, "hourCycle", natIntlLocaleHourCycle, false);
  defBuiltAcc(intlLocaleProto, "caseFirst", natIntlLocaleCaseFirst, false);
  defBuiltAcc(intlLocaleProto, "numeric", natIntlLocaleNumeric, false);
  defBuiltAcc(intlLocaleProto, "numberingSystem", natIntlLocaleNumberingSystem, false);
  addMethods(intlLocaleProto, {{"toString", natIntlLocaleToString},
                               {"maximize", natIntlLocaleMaximize},
                               {"minimize", natIntlLocaleMinimize},
                               {"getCalendars", natIntlLocaleGetCalendars},
                               {"getCollations", natIntlLocaleGetCollations},
                               {"getHourCycles", natIntlLocaleGetHourCycles},
                               {"getNumberingSystems", natIntlLocaleGetNumberingSystems},
                               {"getTimeZones", natIntlLocaleGetTimeZones},
                               {"getTextInfo", natIntlLocaleGetTextInfo},
                               {"getWeekInfo", natIntlLocaleGetWeekInfo}});
  setBuiltinProp(intlLocaleProto, propSymToStringTag, fromPtr(TAG_STR, newString("Intl.Locale", !curRealm)));

  addMethods(urlParamsProto, {{"get", natUrlParamsGet, 1},
                              {"getAll", natUrlParamsGetAll, 1},
                              {"set", natUrlParamsSet, 2},
                              {"append", natUrlParamsAppend, 2},
                              {"delete", natUrlParamsDelete, 1},
                              {"has", natUrlParamsHas, 1},
                              {"sort", natUrlParamsSort},
                              {"toString", natUrlParamsToString},
                              {"entries", natUrlParamsIter<2>},
                              {"keys", natUrlParamsIter<1>},
                              {"values", natUrlParamsIter<0>},
                              {"forEach", natUrlParamsForEach, 1}});
  defBuiltAcc(urlParamsProto, "size", natUrlParamsSize, false);
  setBuiltinProp(urlParamsProto, propSymIterator, getObjProp(urlParamsProto, internProp("entries")));

  addAccs(urlProto, {{"protocol", natUrlGetProtocol, natUrlSetProtocol},
                     {"username", natUrlGetUsername, natUrlSetUsername},
                     {"password", natUrlGetPassword, natUrlSetPassword},
                     {"hostname", natUrlGetHostname, natUrlSetHostname},
                     {"port", natUrlGetPort, natUrlSetPort},
                     {"host", natUrlGetHost, natUrlSetHost},
                     {"pathname", natUrlGetPathname, natUrlSetPathname},
                     {"search", natUrlGetSearch, natUrlSetSearch},
                     {"hash", natUrlGetHash, natUrlSetHash},
                     {"href", natUrlGetHref, natUrlSetHref},
                     {"origin", natUrlGetOrigin, nullptr},
                     {"searchParams", natUrlGetSearchParams, nullptr}});
  addMethods(urlProto, {{"toString", natUrlGetHref}, {"toJSON", natUrlGetHref}});

  defBuiltAcc(textEncoderProto, "encoding", natTextEncEncoding, false);
  addMethods(textEncoderProto, {{"encode", natTextEncEncode}, {"encodeInto", natTextEncEncodeInto, 2}});

  addAccs(textDecoderProto, {{"encoding", natTextDecEncoding, nullptr}, {"fatal", natTextDecFatal, nullptr}});
  addMethod(textDecoderProto, "decode", natTextDecDecode);

  addMethods(symProto, {{"toString", natSymToString}, {"valueOf", natSymValueOf}});
  defBuiltAcc(symProto, "description", natSymDescription, false);
  JSClosure* symToPrimCl = newClosure(nullptr, natSymToPrimitive);
  symToPrimCl->nativeName = "[Symbol.toPrimitive]";
  setBuiltinProp(symProto, propSymToPrimitive, fromPtr(TAG_FUNC, symToPrimCl));
  JSClosure* dateToPrimCl = newClosure(nullptr, natDateToPrimitive);
  dateToPrimCl->nativeName = "[Symbol.toPrimitive]";
  setBuiltinProp(dateProto, propSymToPrimitive, fromPtr(TAG_FUNC, dateToPrimCl));
  symToPrimCl->nativeLen = dateToPrimCl->nativeLen = 1;
  for (JSObject* p : {symProto, dateProto}) {
    p->flags |= OBJ_HAS_META;
    ObjSlabPool::markSlow(p);
    propMeta[p][propSymToPrimitive] = PropMeta{false, false, true};
  }

  addMethods(bigIntProto, {{"toString", natBigIntToString},
                           {"toLocaleString", natBigIntToLocaleString},
                           {"valueOf", natBigIntValueOf}});
  addMethods(weakMapProto, {{"set", natWeakMapSet, 2},
                            {"get", natWeakMapGet, 1},
                            {"has", natWeakMapHas, 1},
                            {"delete", natWeakMapDelete, 1},
                            {"getOrInsert", natWeakMapGetOrInsert, 2},
                            {"getOrInsertComputed", natWeakMapGetOrInsertComputed, 2}});
  addMethods(weakSetProto, {{"add", natWeakSetAdd, 1}, {"has", natWeakSetHas, 1}, {"delete", natWeakSetDelete, 1}});

  defineBuiltinAccH(this, abProto, propByteLength, natAbByteLength<false>, false);
  addAccs(abProto, {{"maxByteLength", natAbMaxByteLength<false>, nullptr},
                    {"resizable", natAbResizable, nullptr},
                    {"detached", natAbDetached, nullptr}});
  addMethods(abProto, {{"slice", natAbSlice<false>, 2},
                       {"resize", natAbResize, 1},
                       {"transfer", natAbTransfer},
                       {"transferToFixedLength", natAbTransferToFixedLength}});

  defineBuiltinAccH(this, dvProto, propBuffer, natDvBuffer, false);
  defineBuiltinAccH(this, dvProto, propByteOffset, natDvByteOffset, false);
  defineBuiltinAccH(this, dvProto, propByteLength, natDvByteLength, false);
  addMethods(dvProto, {{"getInt8", dvGetImpl<int8_t>, 1},
                       {"getUint8", dvGetImpl<uint8_t>, 1},
                       {"getInt16", dvGetImpl<int16_t>, 1},
                       {"getUint16", dvGetImpl<uint16_t>, 1},
                       {"getInt32", dvGetImpl<int32_t>, 1},
                       {"getUint32", dvGetImpl<uint32_t>, 1},
                       {"getFloat32", dvGetImpl<float>, 1},
                       {"getFloat64", dvGetImpl<double>, 1},
                       {"getFloat16", natDvGetFloat16, 1},
                       {"setInt8", dvSetImpl<int8_t>, 2},
                       {"setUint8", dvSetImpl<uint8_t>, 2},
                       {"setInt16", dvSetImpl<int16_t>, 2},
                       {"setUint16", dvSetImpl<uint16_t>, 2},
                       {"setInt32", dvSetImpl<int32_t>, 2},
                       {"setUint32", dvSetImpl<uint32_t>, 2},
                       {"setFloat32", dvSetImpl<float>, 2},
                       {"setFloat64", dvSetImpl<double>, 2},
                       {"setFloat16", natDvSetFloat16, 2},
                       {"getBigInt64", dvGetBig64Impl<true>, 1},
                       {"getBigUint64", dvGetBig64Impl<false>, 1},
                       {"setBigInt64", natDvSetBig64, 2},
                       {"setBigUint64", natDvSetBig64, 2}});
  fnDvGetI32 = getObjProp(dvProto, internProp("getInt32"));
  fnDvGetU32 = getObjProp(dvProto, internProp("getUint32"));
  fnDvSetI32 = getObjProp(dvProto, internProp("setInt32"));
  fnDvSetU32 = getObjProp(dvProto, internProp("setUint32"));

  objectCtor = mkCtor("Object", natObjectCtor, objProto);
  addMethods(objectCtor->props, {{"keys", natObjectKeys, 1},
                                 {"values", natObjectValues, 1},
                                 {"entries", natObjectEntries, 1},
                                 {"fromEntries", natObjectFromEntries, 1},
                                 {"create", natObjectCreate, 2},
                                 {"assign", natObjectAssign, 2},
                                 {"defineProperty", natObjectDefineProperty, 3},
                                 {"defineProperties", natObjectDefineProperties, 2},
                                 {"getOwnPropertyDescriptor", natObjectGetOwnPropDesc, 2},
                                 {"getOwnPropertyDescriptors", natObjectGetOwnPropDescs, 1},
                                 {"getOwnPropertyNames", natObjectGetOwnPropNames, 1},
                                 {"getOwnPropertySymbols", natObjectGetOwnPropSyms, 1},
                                 {"hasOwn", natObjectHasOwn, 2},
                                 {"groupBy", natObjectGroupBy, 2},
                                 {"freeze", natObjectFreeze, 1},
                                 {"isFrozen", natObjectIsFrozen, 1},
                                 {"seal", natObjectSeal, 1},
                                 {"isSealed", natObjectIsSealed, 1},
                                 {"preventExtensions", natObjectPreventExtensions, 1},
                                 {"isExtensible", natObjectIsExtensible, 1},
                                 {"getPrototypeOf", natObjectGetProto, 1},
                                 {"setPrototypeOf", natObjectSetProto, 2},
                                 {"is", natObjectIs, 2}});

  arrayCtor = mkCtor("Array", natArrayCtor, arrProto);
  addMethods(arrayCtor->props, {{"isArray", natArrayIsArray, 1}, {"from", natArrayFrom, 1}, {"fromAsync", natArrayFromAsync, 1}, {"of", natArrayOf, 0}});
  defineBuiltinAccH(this, arrayCtor->props, propSymSpecies, natSelfIter, false);

  fnCtor = mkCtor("Function", natFunctionCtor, fnProto);
  setBuiltinProp(fnProto, propConstructor, fromPtr(TAG_FUNC, fnCtor));
  fnProto->flags |= OBJ_HAS_META;
  ObjSlabPool::markSlow(fnProto);
  propMeta[fnProto][propConstructor] = PropMeta{true, false, true};
  auto mkHiddenCtor = [&](const char* name, JSNativeFn fn, JSObject* protoObj) { return mkHiddenCtorH(this, name, fn, protoObj); };
  asyncFnCtor = mkHiddenCtor("AsyncFunction", natAsyncFunctionCtor, asyncFnProto);
  setBuiltinProp(asyncFnProto, propSymToStringTag, fromPtr(TAG_STR, newString("AsyncFunction", !curRealm)));
  genFnCtor = mkHiddenCtor("GeneratorFunction", natGeneratorFunctionCtor, genFnProto);
  setBuiltinProp(genFnProto, propSymToStringTag, fromPtr(TAG_STR, newString("GeneratorFunction", !curRealm)));
  setBuiltinProp(genFnProto, propPrototype, fromPtr(TAG_OBJ, genProto));
  asyncGenFnCtor = mkHiddenCtor("AsyncGeneratorFunction", natAsyncGeneratorFunctionCtor, asyncGenFnProto);
  setBuiltinProp(asyncGenFnProto, propSymToStringTag, fromPtr(TAG_STR, newString("AsyncGeneratorFunction", !curRealm)));
  setBuiltinProp(asyncGenFnProto, propPrototype, fromPtr(TAG_OBJ, asyncGenProto));
  setBuiltinProp(genProto, propConstructor, fromPtr(TAG_OBJ, genFnProto));
  setBuiltinProp(asyncGenProto, propConstructor, fromPtr(TAG_OBJ, asyncGenFnProto));
  for (JSObject* o : {asyncFnProto, genFnProto, asyncGenFnProto, genProto, asyncGenProto}) {
    o->flags |= OBJ_HAS_META;
    ObjSlabPool::markSlow(o);
    propMeta[o][propConstructor] = PropMeta{false, false, true};
    if (o == genFnProto || o == asyncGenFnProto)
      propMeta[o][propPrototype] = PropMeta{false, false, true};
  }
  for (JSClosure* c : {asyncFnCtor, genFnCtor, asyncGenFnCtor}) {
    c->superCtor = fromPtr(TAG_FUNC, fnCtor);
    c->props->proto = fnCtor->props;
  }

  taCtor = mkHiddenCtor("TypedArray", [](JSRuntime* r, JSVal, const JSVal*, u32) -> JSVal { r->throwTypeError("Abstract class TypedArray not directly constructable"); }, taProto);
  addMethods(taCtor->props, {{"from", natTaFrom, 1}, {"of", natTaOf, 0}});
  defineBuiltinAccH(this, taCtor->props, propSymSpecies, natSelfIter, false);
  u32 pidBpe = internProp("BYTES_PER_ELEMENT");
  auto mkTaCtor = [&](u32 kind, const char* name, JSNativeFn fn, JSObject* proto, double bpe) {
    JSObject* tp = (proto == u8Proto) ? u8Proto : newBuiltinObj(taProto);
    taProtos[kind] = tp;
    JSClosure* c = mkCtor(name, fn, tp);
    c->flags |= CL_NEW_ONLY;
    c->superCtor = fromPtr(TAG_FUNC, taCtor);
    c->props->proto = taCtor->props;
    c->nativeLen = 3;
    setBuiltinProp(c->props, pidBpe, fromNum(bpe));
    setBuiltinProp(tp, pidBpe, fromNum(bpe));
    return c;
  };
  f64Ctor = mkTaCtor(TA_F64, "Float64Array", natTaCtor<TA_F64>, taProto, 8.0);
  i32Ctor = mkTaCtor(TA_I32, "Int32Array", natTaCtor<TA_I32>, taProto, 4.0);
  u8Ctor = mkTaCtor(TA_U8, "Uint8Array", natTaCtor<TA_U8>, u8Proto, 1.0);
  addMethods(u8Ctor->props, {{"fromBase64", natUint8FromBase64, 1}, {"fromHex", natUint8FromHex, 1}});
  u8cCtor = mkTaCtor(TA_U8C, "Uint8ClampedArray", natTaCtor<TA_U8C>, taProto, 1.0);
  f32Ctor = mkTaCtor(TA_F32, "Float32Array", natTaCtor<TA_F32>, taProto, 4.0);
  u32Ctor = mkTaCtor(TA_U32, "Uint32Array", natTaCtor<TA_U32>, taProto, 4.0);
  i16Ctor = mkTaCtor(TA_I16, "Int16Array", natTaCtor<TA_I16>, taProto, 2.0);
  u16Ctor = mkTaCtor(TA_U16, "Uint16Array", natTaCtor<TA_U16>, taProto, 2.0);
  f16Ctor = mkTaCtor(TA_F16, "Float16Array", natTaCtor<TA_F16>, taProto, 2.0);
  i8Ctor = mkTaCtor(TA_I8, "Int8Array", natTaCtor<TA_I8>, taProto, 1.0);
  bi64Ctor = mkTaCtor(TA_I64, "BigInt64Array", natTaCtor<TA_I64>, taProto, 8.0);
  bu64Ctor = mkTaCtor(TA_U64, "BigUint64Array", natTaCtor<TA_U64>, taProto, 8.0);

  if (enableNodeHostAPIs) {
    bufferCtor = mkCtor("Buffer", natBufferCtor, bufProto);
    addMethods(bufferCtor->props, {{"from", natBufferFrom},
                                   {"alloc", natBufferAlloc},
                                   {"allocUnsafe", natBufferAllocUnsafe},
                                   {"concat", natBufferConcat},
                                   {"isBuffer", natBufferIsBuffer},
                                   {"byteLength", natBufferByteLength},
                                   {"compare", natBufferStaticCompare}});
  }

  mapCtor = mkCtor("Map", natMapCtor, mapProto);
  mapCtor->flags |= CL_NEW_ONLY;
  defineBuiltinAccH(this, mapCtor->props, propSymSpecies, natSelfIter, false);
  addMethod(mapCtor->props, "groupBy", natMapGroupBy, 2);
  setCtor = mkCtor("Set", natSetCtor, setProto);
  setCtor->flags |= CL_NEW_ONLY;
  defineBuiltinAccH(this, setCtor->props, propSymSpecies, natSelfIter, false);
  reCtor = mkCtor("RegExp", natRegExpCtor, reProto);
  defineBuiltinAccH(this, reCtor->props, propSymSpecies, natSelfIter, false);
  addMethod(reCtor->props, "escape", natRegExpEscape, 1);
  addAccs(reCtor->props, {{"input", natReLegacyProp<0>, natReLegacySet},
                          {"$_", natReLegacyProp<0>, natReLegacySet},
                          {"lastMatch", natReLegacyProp<1>, natReLegacySet},
                          {"$&", natReLegacyProp<1>, natReLegacySet},
                          {"lastParen", natReLegacyProp<2>, natReLegacySet},
                          {"$+", natReLegacyProp<2>, natReLegacySet},
                          {"leftContext", natReLegacyProp<3>, natReLegacySet},
                          {"$`", natReLegacyProp<3>, natReLegacySet},
                          {"rightContext", natReLegacyProp<4>, natReLegacySet},
                          {"$'", natReLegacyProp<4>, natReLegacySet},
                          {"$1", natReLegacyProp<5>, natReLegacySet},
                          {"$2", natReLegacyProp<6>, natReLegacySet},
                          {"$3", natReLegacyProp<7>, natReLegacySet},
                          {"$4", natReLegacyProp<8>, natReLegacySet},
                          {"$5", natReLegacyProp<9>, natReLegacySet},
                          {"$6", natReLegacyProp<10>, natReLegacySet},
                          {"$7", natReLegacyProp<11>, natReLegacySet},
                          {"$8", natReLegacyProp<12>, natReLegacySet},
                          {"$9", natReLegacyProp<13>, natReLegacySet}});

  iteratorCtor = mkCtor("Iterator", natIteratorCtor, iterProto);
  for (const bool isSet : {false, true}) {
    JSClosure* cl = newClosure(nullptr, isSet ? natIterCtorSet : natIterCtorGet, isSet ? 0 : 1);
    cl->nativeName = isSet ? "set constructor" : "get constructor";
    cl->nativeLen = isSet;
    defineAccessor(iterProto, propConstructor, fromPtr(TAG_FUNC, cl), isSet);
    if (!isSet)
      cl->upvals[0] = newUpval(fromPtr(TAG_FUNC, iteratorCtor));
  }
  propMeta[iterProto][propConstructor] = PropMeta{false, false, true};
  addMethods(iteratorCtor->props, {{"from", natIteratorFrom, 1}, {"concat", natIteratorConcat}});
  dispStackCtor = mkCtor("DisposableStack", natDispStackCtor, dispStackProto);
  asyncDispStackCtor = mkCtor("AsyncDisposableStack", natAsyncDispStackCtor, asyncDispStackProto);
  initDispProtos();

  promiseCtor = mkCtor("Promise", natPromiseCtor, promiseProto);
  promiseCtor->flags |= CL_NEW_ONLY;
  defineBuiltinAccH(this, promiseCtor->props, propSymSpecies, natSelfIter, false);
  addMethods(promiseCtor->props, {{"resolve", natPromiseResolveOf, 1},
                                  {"reject", natPromiseReject, 1},
                                  {"all", natPromiseJoin<Join::All>, 1},
                                  {"race", natPromiseJoin<Join::Race>, 1},
                                  {"allSettled", natPromiseJoin<Join::Settled>, 1},
                                  {"any", natPromiseJoin<Join::Any>, 1},
                                  {"withResolvers", natPromiseWithResolvers},
                                  {"try", natPromiseTry, 1}});

  symCtor = mkCtor("Symbol", natSymCtor, symProto);
  symCtor->flags &= ~CL_CTOR;
  addMethods(symCtor->props, {{"for", natSymFor, 1}, {"keyFor", natSymKeyFor, 1}});
  struct SymProp {
    const char* name;
    u32 id;
  };
  for (const auto& sp : std::initializer_list<SymProp>{{"iterator", symIterator},
                                                       {"asyncIterator", symAsyncIterator},
                                                       {"toPrimitive", symToPrimitive},
                                                       {"toStringTag", symToStringTag},
                                                       {"dispose", symDispose},
                                                       {"asyncDispose", symAsyncDispose},
                                                       {"hasInstance", symHasInstance},
                                                       {"isConcatSpreadable", symIsConcatSpreadable},
                                                       {"species", symSpecies},
                                                       {"match", symMatch},
                                                       {"matchAll", symMatchAll},
                                                       {"replace", symReplace},
                                                       {"search", symSearch},
                                                       {"split", symSplit},
                                                       {"unscopables", symUnscopables}})
    setBuiltinProp(symCtor->props, internProp(sp.name), fromSym(sp.id));

  bigIntCtor = mkCtor("BigInt", natBigIntCtor, bigIntProto);
  bigIntCtor->flags &= ~CL_CTOR;
  addMethods(bigIntCtor->props, {{"asIntN", natBigIntWrapN<true>, 2}, {"asUintN", natBigIntWrapN<false>, 2}});
  weakMapCtor = mkCtor("WeakMap", natWeakMapCtor, weakMapProto);
  weakMapCtor->flags |= CL_NEW_ONLY;
  weakSetCtor = mkCtor("WeakSet", natWeakSetCtor, weakSetProto);
  weakSetCtor->flags |= CL_NEW_ONLY;
  weakRefCtor = mkCtor("WeakRef", natWeakRefCtor, weakRefProto);
  weakRefCtor->flags |= CL_NEW_ONLY;
  finRegCtor = mkCtor("FinalizationRegistry", natFinRegCtor, finRegProto);
  finRegCtor->flags |= CL_NEW_ONLY;

  if (enableNodeHostAPIs) {
    eventEmitterCtor = mkCtor("EventEmitter", natEventEmitterCtor, eventEmitterProto);
    setBuiltinProp(eventEmitterCtor->props, internProp("EventEmitter"), fromPtr(TAG_FUNC, eventEmitterCtor));
    setBuiltinProp(eventEmitterCtor->props, internProp("default"), fromPtr(TAG_FUNC, eventEmitterCtor));
    eventsModVal = fromPtr(TAG_FUNC, eventEmitterCtor);
  }

  eventCtor = mkCtor("Event", natEventCtor, eventProto);
  customEventCtor = mkCtor("CustomEvent", natCustomEventCtor, customEventProto);
  eventTargetCtor = mkCtor("EventTarget", natEventTargetCtor, eventTargetProto);
  abortSignalCtor = mkCtor("AbortSignal", natAbortSignalCtor, abortSignalProto);
  addMethods(abortSignalCtor->props,
             {{"abort", natAbortSignalStaticAbort}, {"timeout", natAbortSignalTimeout}, {"any", natAbortSignalAny}});
  abortCtrlCtor = mkCtor("AbortController", natAbortCtrlCtor, abortCtrlProto);

  abCtor = mkCtor("ArrayBuffer", natAbCtor, abProto);
  abCtor->flags |= CL_NEW_ONLY;
  defineBuiltinAccH(this, abCtor->props, propSymSpecies, natSelfIter, false);
  addMethod(abCtor->props, "isView", natAbIsView, 1);
  setBuiltinProp(abProto, propSymToStringTag, fromPtr(TAG_STR, newString("ArrayBuffer", !curRealm)));
  dvCtor = mkCtor("DataView", natDvCtor, dvProto);
  dvCtor->flags |= CL_NEW_ONLY;
  setBuiltinProp(dvProto, propSymToStringTag, fromPtr(TAG_STR, newString("DataView", !curRealm)));

  proxyCtor = newClosure(nullptr, natProxyCtor, 0);
  proxyCtor->flags |= CL_CTOR | CL_NEW_ONLY;
  proxyCtor->nativeName = "Proxy";
  proxyCtor->nativeLen = 2;
  proxyCtor->props = newBuiltinObj(fnProto);
  addMethod(proxyCtor->props, "revocable", natProxyRevocable, 2);
  setBuiltinGlobal("Proxy", fromPtr(TAG_FUNC, proxyCtor));

  JSObject* reflObj = newBuiltinObj(objProto, false);
  addMethods(reflObj, {{"get", natReflectGet, 2},
                       {"set", natReflectSet, 3},
                       {"has", natReflectHas, 2},
                       {"deleteProperty", natReflectDel, 2},
                       {"apply", natReflectApply, 3},
                       {"construct", natReflectConstruct, 2},
                       {"ownKeys", natReflectOwnKeys, 1},
                       {"getPrototypeOf", natReflectGetProtoOf, 1},
                       {"setPrototypeOf", natReflectSetProtoOf, 2},
                       {"isExtensible", natReflectIsExtensible, 1},
                       {"preventExtensions", natReflectPreventExtensions, 1},
                       {"getOwnPropertyDescriptor", natReflectGetOwnPropDesc, 2},
                       {"defineProperty", natReflectDefineProperty, 3}});
  setBuiltinProp(reflObj, propSymToStringTag, fromPtr(TAG_STR, newString("Reflect", !curRealm)));
  reflectVal = fromPtr(TAG_OBJ, reflObj);
  setBuiltinGlobal("Reflect", reflectVal);

  JSObject* intlObj = newBuiltinObj(objProto, false);
  intlNumCtor = mkHiddenCtor("NumberFormat", natIntlNumFmtCtor, intlNumProto);
  intlDtCtor = mkHiddenCtor("DateTimeFormat", natIntlDtFmtCtor, intlDtProto);
  intlColCtor = mkHiddenCtor("Collator", natIntlColCtor, intlColProto);
  intlPlurCtor = mkHiddenCtor("PluralRules", natIntlPluralCtor, intlPlurProto);
  intlListCtor = mkHiddenCtor("ListFormat", natIntlListCtor, intlListProto);
  intlRtfCtor = mkHiddenCtor("RelativeTimeFormat", natIntlRtfCtor, intlRtfProto);
  intlSegCtor = mkHiddenCtor("Segmenter", natIntlSegCtor, intlSegProto);
  intlDispCtor = mkHiddenCtor("DisplayNames", natIntlDispCtor, intlDispProto);
  intlDispCtor->nativeLen = 2;
  intlDurCtor = mkHiddenCtor("DurationFormat", natIntlDurCtor, intlDurProto);
  intlLocaleCtor = mkHiddenCtor("Locale", natIntlLocaleCtor, intlLocaleProto);
  for (JSClosure* c : {intlPlurCtor, intlListCtor, intlRtfCtor, intlSegCtor, intlDispCtor, intlDurCtor, intlLocaleCtor})
    c->flags |= CL_NEW_ONLY;
  intlLocaleCtor->nativeLen = 1;
  for (JSClosure* ic : {intlNumCtor, intlDtCtor, intlColCtor, intlPlurCtor, intlListCtor,
                        intlRtfCtor, intlSegCtor, intlDispCtor, intlDurCtor})
    addMethod(ic->props, "supportedLocalesOf", natIntlSupportedLocalesOf, 1);
  setBuiltinProp(intlObj, internProp("NumberFormat"), fromPtr(TAG_FUNC, intlNumCtor));
  setBuiltinProp(intlObj, internProp("DateTimeFormat"), fromPtr(TAG_FUNC, intlDtCtor));
  setBuiltinProp(intlObj, internProp("Collator"), fromPtr(TAG_FUNC, intlColCtor));
  setBuiltinProp(intlObj, internProp("PluralRules"), fromPtr(TAG_FUNC, intlPlurCtor));
  setBuiltinProp(intlObj, internProp("ListFormat"), fromPtr(TAG_FUNC, intlListCtor));
  setBuiltinProp(intlObj, internProp("RelativeTimeFormat"), fromPtr(TAG_FUNC, intlRtfCtor));
  setBuiltinProp(intlObj, internProp("Segmenter"), fromPtr(TAG_FUNC, intlSegCtor));
  setBuiltinProp(intlObj, internProp("DisplayNames"), fromPtr(TAG_FUNC, intlDispCtor));
  setBuiltinProp(intlObj, internProp("DurationFormat"), fromPtr(TAG_FUNC, intlDurCtor));
  setBuiltinProp(intlObj, internProp("Locale"), fromPtr(TAG_FUNC, intlLocaleCtor));
  addMethods(intlObj, {{"getCanonicalLocales", natIntlGetCanonicalLocales, 1},
                       {"supportedValuesOf", natIntlSupportedValuesOf, 1}});
  setBuiltinProp(intlObj, propSymToStringTag, fromPtr(TAG_STR, newString("Intl", !curRealm)));
  intlVal = fromPtr(TAG_OBJ, intlObj);
  setBuiltinGlobal("Intl", intlVal);

  JSObject* jsonObj = newBuiltinObj(objProto, false);
  addMethods(jsonObj, {{"parse", natJsonParse, 2}, {"stringify", natJsonStringify, 3}, {"rawJSON", natJsonRawJson, 1}, {"isRawJSON", natJsonIsRawJson, 1}});
  setBuiltinProp(jsonObj, propSymToStringTag, fromPtr(TAG_STR, newString("JSON", !curRealm)));
  jsonVal = fromPtr(TAG_OBJ, jsonObj);
  setBuiltinGlobal("JSON", jsonVal);

  stringCtor = mkCtor("String", natStringCtor, strProto);
  addMethods(stringCtor->props,
             {{"fromCharCode", natWithNumbers<natStringFromCharCode, ~0u>, 1},
              {"fromCodePoint", natStringFromCodePoint, 1},
              {"raw", [](JSRuntime* r, JSVal, const JSVal* a, u32 n) -> JSVal {
                 if (n == 0 || isNullish(a[0]))
                   r->throwTypeError("Cannot convert undefined or null to object");
                 JSVal raw = r->getProp(a[0], r->internProp("raw"));
                 if (isNullish(raw))
                   r->throwTypeError("Cannot convert undefined or null to object");
                 const uint64_t litLen = toGenericLen(r, raw);
                 std::string out;
                 for (uint64_t i = 0; i < litLen; i++) {
                   out += r->toText(r->getElem(raw, fromNum((double)i)));
                   if (i + 1 < litLen && i + 1 < n)
                     out += r->toText(a[i + 1]);
                   if (out.size() > kMaxStrLen)
                     r->throwRangeError("Invalid string length");
                 }
                 return fromPtr(TAG_STR, r->newString(out));
               },
               1}});
  fnStrFromCharCode = getObjProp(stringCtor->props, internProp("fromCharCode"));

  numberCtor = mkCtor("Number", natNumberCtor, numProto);
  addMethods(numberCtor->props, {{"isNaN", natNumIsNaN, 1},
                                 {"isFinite", natNumIsFinite, 1},
                                 {"isInteger", natNumIsInt, 1},
                                 {"isSafeInteger", natNumIsSafeInt, 1}});
  struct NumConst {
    const char* name;
    double val;
  };
  for (const auto& nc : std::initializer_list<NumConst>{{"MAX_SAFE_INTEGER", 9007199254740991.0},
                                                        {"MIN_SAFE_INTEGER", -9007199254740991.0},
                                                        {"EPSILON", 2.220446049250313e-16},
                                                        {"MAX_VALUE", 1.7976931348623157e+308},
                                                        {"MIN_VALUE", 5e-324},
                                                        {"POSITIVE_INFINITY", INFINITY},
                                                        {"NEGATIVE_INFINITY", -INFINITY},
                                                        {"NaN", std::nan("")}})
    setObjProp(numberCtor->props, internProp(nc.name), fromNum(nc.val));

  errorCtor = mkCtor("Error", natErrorCtor, errorProto);
  addMethod(errorCtor->props, "isError", natErrorIsError, 1);
  typeErrorCtor = mkCtor("TypeError", natTypeErrorCtor, typeErrorProto);
  rangeErrorCtor = mkCtor("RangeError", natRangeErrorCtor, rangeErrorProto);
  refErrorCtor = mkCtor("ReferenceError", natRefErrorCtor, refErrorProto);
  syntaxErrorCtor = mkCtor("SyntaxError", natSyntaxErrorCtor, syntaxErrorProto);
  uriErrorCtor = mkCtor("URIError", natURIErrorCtor, uriErrorProto);
  evalErrorCtor = mkCtor("EvalError", [](JSRuntime* r, JSVal th, const JSVal* a, u32 n) -> JSVal { return makeNamedError(r, th, "EvalError", a, n); }, evalErrorProto);
  aggErrorCtor = mkCtor("AggregateError", natAggregateErrorCtor, aggErrorProto);
  suppressedErrorCtor = mkCtor("SuppressedError", natSuppressedErrorCtor, suppressedErrorProto);
  errorCtor->nativeLen = 1;
  for (JSClosure* c : {typeErrorCtor, rangeErrorCtor, refErrorCtor, syntaxErrorCtor, uriErrorCtor, evalErrorCtor, aggErrorCtor, suppressedErrorCtor}) {
    c->superCtor = fromPtr(TAG_FUNC, errorCtor);
    c->props->proto = errorCtor->props;
    c->nativeLen = c == suppressedErrorCtor ? 3 : c == aggErrorCtor ? 2
                                                                    : 1;
  }
  memoryError = asPtr<JSObject>(newErrorObj("RangeError", "Out of memory"));
  domExceptionCtor = mkCtor("DOMException", natDomExceptionCtor, domExceptionProto);
  for (const auto& dc : std::initializer_list<NumConst>{{"INDEX_SIZE_ERR", 1},
                                                        {"DOMSTRING_SIZE_ERR", 2},
                                                        {"HIERARCHY_REQUEST_ERR", 3},
                                                        {"WRONG_DOCUMENT_ERR", 4},
                                                        {"INVALID_CHARACTER_ERR", 5},
                                                        {"NO_DATA_ALLOWED_ERR", 6},
                                                        {"NO_MODIFICATION_ALLOWED_ERR", 7},
                                                        {"NOT_FOUND_ERR", 8},
                                                        {"NOT_SUPPORTED_ERR", 9},
                                                        {"INUSE_ATTRIBUTE_ERR", 10},
                                                        {"INVALID_STATE_ERR", 11},
                                                        {"SYNTAX_ERR", 12},
                                                        {"INVALID_MODIFICATION_ERR", 13},
                                                        {"NAMESPACE_ERR", 14},
                                                        {"INVALID_ACCESS_ERR", 15},
                                                        {"VALIDATION_ERR", 16},
                                                        {"TYPE_MISMATCH_ERR", 17},
                                                        {"SECURITY_ERR", 18},
                                                        {"NETWORK_ERR", 19},
                                                        {"ABORT_ERR", 20},
                                                        {"URL_MISMATCH_ERR", 21},
                                                        {"QUOTA_EXCEEDED_ERR", 22},
                                                        {"TIMEOUT_ERR", 23},
                                                        {"INVALID_NODE_TYPE_ERR", 24},
                                                        {"DATA_CLONE_ERR", 25}}) {
    setBuiltinProp(domExceptionCtor->props, internProp(dc.name), fromNum(dc.val));
    setBuiltinProp(domExceptionProto, internProp(dc.name), fromNum(dc.val));
  }
  boolCtor = mkCtor("Boolean", natBooleanCtor, boolProto);

  JSObject* math = newBuiltinObj(objProto, false);
  setBuiltinProp(math, propSymToStringTag, fromPtr(TAG_STR, newString("Math", !curRealm)));
  for (const auto& mc : std::initializer_list<NumConst>{{"PI", 3.14159265358979323846},
                                                        {"E", 2.71828182845904523536},
                                                        {"SQRT2", 1.41421356237309504880},
                                                        {"SQRT1_2", 0.70710678118654752440},
                                                        {"LN2", 0.69314718055994530942},
                                                        {"LN10", 2.30258509299404568402},
                                                        {"LOG2E", 1.44269504088896340736},
                                                        {"LOG10E", 0.43429448190325182765}})
    setBuiltinProp(math, internProp(mc.name), fromNum(mc.val));
  addMethods(math, {{"sqrt", natMathSqrt, 1},
                    {"abs", natMathAbs, 1},
                    {"floor", natMathFloor, 1},
                    {"ceil", natMathCeil, 1},
                    {"round", natMathRound, 1},
                    {"trunc", natMathTrunc, 1},
                    {"min", natMathMin, 2},
                    {"max", natMathMax, 2},
                    {"sin", natMathSin, 1},
                    {"cos", natMathCos, 1},
                    {"tan", natMathTan, 1},
                    {"asin", natMath1<std::asin>, 1},
                    {"acos", natMath1<std::acos>, 1},
                    {"atan", natMath1<std::atan>, 1},
                    {"atan2", natMathAtan2, 2},
                    {"exp", natMathExp, 1},
                    {"expm1", natMath1<std::expm1>, 1},
                    {"log", natMathLog, 1},
                    {"log2", natMath1<std::log2>, 1},
                    {"log10", natMath1<std::log10>, 1},
                    {"log1p", natMath1<std::log1p>, 1},
                    {"cbrt", natMath1<jsCbrt>, 1},
                    {"sinh", natMath1<std::sinh>, 1},
                    {"cosh", natMath1<std::cosh>, 1},
                    {"tanh", natMath1<std::tanh>, 1},
                    {"asinh", natMath1<std::asinh>, 1},
                    {"acosh", natMath1<std::acosh>, 1},
                    {"atanh", natMath1<std::atanh>, 1},
                    {"hypot", [](JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
                       std::vector<double> vals;
                       vals.reserve(n);
                       bool hasInf = false, hasNaN = false;
                       for (u32 i = 0; i < n; i++) {
                         double v = rt->toNumberVal(a[i]);
                         vals.push_back(v);
                         if (std::isinf(v))
                           hasInf = true;
                         else if (std::isnan(v))
                           hasNaN = true;
                       }
                       if (hasInf)
                         return fromNum(INFINITY);
                       if (hasNaN)
                         return fromNum(std::nan(""));
                       double mx = 0.0;
                       for (double v : vals)
                         mx = std::max(mx, std::fabs(v));
                       if (mx == 0.0)
                         return fromNum(0.0);
                       double sum = 0.0;
                       for (double v : vals) {
                         double r = v / mx;
                         sum += r * r;
                       }
                       return fromNum(mx * std::sqrt(sum));
                     },
                     2},
                    {"pow", natMathPow, 2},
                    {"imul", natMathImul, 2},
                    {"clz32", natMathClz32, 1},
                    {"fround", natMathFround, 1},
                    {"f16round", natMathF16round, 1},
                    {"sign", natMathSign, 1},
                    {"random", natMathRandom, 0},
                    {"sumPrecise", natMathSumPrecise, 1}});
  mathVal = fromPtr(TAG_OBJ, math);
  setBuiltinGlobal("Math", mathVal);

  JSObject* con = newBuiltinObj(objProto, false);
  addMethods(con, {{"log", natConsoleLog},
                   {"info", natConsoleLog},
                   {"debug", natConsoleLog},
                   {"warn", natConsoleErr},
                   {"error", natConsoleErr},
                   {"assert", natConsoleAssert},
                   {"time", natConsoleTime},
                   {"timeEnd", natConsoleTimeEnd},
                   {"timeLog", natConsoleTimeLog},
                   {"count", natConsoleCount},
                   {"countReset", natConsoleCountReset},
                   {"dir", natConsoleDir}});
  consoleVal = fromPtr(TAG_OBJ, con);
  setBuiltinGlobal("console", consoleVal);

  dateCtor = mkCtor("Date", natDateCtor, dateProto);
  addMethods(dateCtor->props, {{"now", natDateNow}, {"parse", natDateParse, 1}, {"UTC", natWithNumbers<natDateUTC, 127>, 7}});
  dateVal = fromPtr(TAG_FUNC, dateCtor);

  urlCtor = mkCtor("URL", natUrlCtor, urlProto);
  addMethods(urlCtor->props, {{"canParse", natUrlCanParse, 1}, {"parse", natUrlParse, 1}});
  urlParamsCtor = mkCtor("URLSearchParams", natUrlParamsCtor, urlParamsProto);
  textEncoderCtor = mkCtor("TextEncoder", natTextEncoderCtor, textEncoderProto);
  textDecoderCtor = mkCtor("TextDecoder", natTextDecoderCtor, textDecoderProto);
  for (JSClosure* c : {urlCtor, urlParamsCtor, textEncoderCtor, textDecoderCtor})
    c->flags |= CL_NEW_ONLY;
  for (const auto& [proto, name] : std::initializer_list<std::pair<JSObject*, const char*>>{
           {symProto, "Symbol"}, {bigIntProto, "BigInt"}, {weakMapProto, "WeakMap"}, {weakSetProto, "WeakSet"}, {weakRefProto, "WeakRef"}, {finRegProto, "FinalizationRegistry"}, {dispStackProto, "DisposableStack"}, {asyncDispStackProto, "AsyncDisposableStack"}, {eventProto, "Event"}, {customEventProto, "CustomEvent"}, {eventTargetProto, "EventTarget"}, {abortSignalProto, "AbortSignal"}, {abortCtrlProto, "AbortController"}, {domExceptionProto, "DOMException"}, {urlProto, "URL"}, {urlParamsProto, "URLSearchParams"}, {textEncoderProto, "TextEncoder"}, {textDecoderProto, "TextDecoder"}})
    setBuiltinProp(proto, propSymToStringTag, fromPtr(TAG_STR, newString(name, !curRealm)));

  JSObject* pf = newBuiltinObj(objProto, false);
  addMethod(pf, "now", natPerfNow);
  perfVal = fromPtr(TAG_OBJ, pf);
  setBuiltinGlobal("performance", perfVal);

  for (const auto& gf : std::initializer_list<BuiltinMethodSpec>{{"parseInt", natParseInt, 2},
                                                                 {"parseFloat", natParseFloat, 1},
                                                                 {"isNaN", natWithNumbers<natIsNaN, 1>, 1},
                                                                 {"isFinite", natWithNumbers<natIsFinite, 1>, 1},
                                                                 {"encodeURI", natEncodeURI, 1},
                                                                 {"decodeURI", natDecodeURI, 1},
                                                                 {"encodeURIComponent", natEncodeURIComponent, 1},
                                                                 {"decodeURIComponent", natDecodeURIComponent, 1},
                                                                 {"escape", natEscape, 1},
                                                                 {"unescape", natUnescape, 1},
                                                                 {"atob", natAtob, 1},
                                                                 {"btoa", natBtoa, 1},
                                                                 {"structuredClone", natStructuredClone, 1},
                                                                 {"queueMicrotask", natQueueMicrotask, 1},
                                                                 {"setTimeout", natSetTimeout, 1},
                                                                 {"clearTimeout", natClearTimeout},
                                                                 {"setInterval", natSetInterval, 1},
                                                                 {"clearInterval", natClearTimeout}}) {
    JSVal fnv = mkNamed(gf.fn, gf.name, gf.len);
    setBuiltinGlobal(gf.name, fnv);
    if (gf.fn == natParseInt || gf.fn == natParseFloat)
      setBuiltinProp(numberCtor->props, internProp(gf.name), fnv);
    if (gf.fn == natParseInt)
      fnParseInt = fnv;
  }
  if (first) {
    u32 gNaN = internGlobal("NaN"), gInf = internGlobal("Infinity"), gUnd = internGlobal("undefined");
    globals[gNaN] = fromNum(std::nan(""));
    globals[gInf] = fromNum(INFINITY);
    globals[gUnd] = JS_UNDEF;
    globalIsConst[gNaN] = globalIsConst[gInf] = globalIsConst[gUnd] = 1;
    globalNonConfig[gNaN] = globalNonConfig[gInf] = globalNonConfig[gUnd] = 1;
    globalConst[gNaN] = globalConst[gInf] = globalConst[gUnd] = 1;
  }
  for (const auto& [name, len] : std::initializer_list<std::pair<const char*, int>>{
           {"Array", 1}, {"ArrayBuffer", 1}, {"BigInt", 1}, {"Boolean", 1}, {"DataView", 1}, {"Date", 7}, {"FinalizationRegistry", 1}, {"Function", 1}, {"Number", 1}, {"Object", 1}, {"Promise", 1}, {"RegExp", 2}, {"String", 1}, {"WeakRef", 1}, {"Event", 1}, {"URL", 1}})
    asPtr<JSClosure>(first ? globals[internGlobal(name)] : getObjProp(realmGlobals, internProp(name)))->nativeLen = (int8_t)len;
  for (JSClosure* c : {asyncFnCtor, genFnCtor, asyncGenFnCtor})
    c->nativeLen = 1;
  evalFnVal = mkNamed(natEval, "eval", 1);
  setBuiltinGlobal("eval", evalFnVal);

  if (first) {
    globalThisVal = fromPtr(TAG_OBJ, newBuiltinObj(objProto, false));
    makeGlobalObject(globalThisVal, 0);
    setBuiltinGlobal("globalThis", globalThisVal);
  } else {
    nextBuiltinShape++;  // the host has the global object of another realm
  }
  if (enableNodeHostAPIs)
    setBuiltinGlobal("global", globalThisVal);

  JSObject* cryptoObj = newBuiltinObj(objProto, false);
  addMethods(cryptoObj, {{"randomUUID", natCryptoRandomUUID},
                         {"getRandomValues", natCryptoGetRandomValues}});
  if (enableNodeHostAPIs) {
    addMethods(cryptoObj, {{"randomBytes", natCryptoRandomBytes},
                           {"createHash", natCryptoCreateHash},
                           {"createHmac", natCryptoCreateHmac}});
    defBuiltAcc(cryptoObj, "subtle", natCryptoGetSubtle, false);
  }
  if (first)  // the module has that of the first realm, and keeps none of the others
    cryptoModVal = fromPtr(TAG_OBJ, cryptoObj);
  setBuiltinGlobal("crypto", fromPtr(TAG_OBJ, cryptoObj));

  if (enableNodeHostAPIs) {
    // Live Proxy-backed process.env + process object
    JSObject* envTarget = newBuiltinObj(objProto, false);
    JSObject* envHandler = newBuiltinObj(objProto, false);
    addMethods(envHandler, {{"get", natEnvGet},
                            {"set", natEnvSet},
                            {"has", natEnvHas},
                            {"deleteProperty", natEnvDel},
                            {"ownKeys", natEnvOwnKeys}});
    JSObject* envProxy = newObject(proxyShapeId, nullptr);
    envProxy->flags |= OBJ_PROXY;
    attachNative<JSProxy, NK_PROXY>(envProxy, JSProxy{fromPtr(TAG_OBJ, envTarget), fromPtr(TAG_OBJ, envHandler), false, false});
    processEnvVal = fromPtr(TAG_OBJ, envProxy);

    JSObject* proc = newBuiltinObj(objProto, false);
    setBuiltinProp(proc, internProp("env"), processEnvVal);
    addMethod(proc, "cwd", natProcCwd);
    addMethod(proc, "chdir", natProcChdir);
    addMethod(proc, "exit", natProcExit);
    addMethod(proc, "nextTick", natProcNextTick);
    JSClosure* hrt = newClosure(nullptr, natProcHrtime);
    hrt->props = newBuiltinObj(fnProto, false);
    addMethod(hrt->props, "bigint", natProcHrtimeBigInt);
    setBuiltinProp(proc, internProp("hrtime"), fromPtr(TAG_FUNC, hrt));
#if defined(__APPLE__)
    const char* platName = "darwin";
#elif defined(_WIN32)
    const char* platName = "win32";
#else
    const char* platName = "linux";
#endif
    const char* archName = hostArchStr();
    setBuiltinProp(proc, internProp("platform"), fromPtr(TAG_STR, newString(platName, !curRealm)));
    setBuiltinProp(proc, internProp("arch"), fromPtr(TAG_STR, newString(archName, !curRealm)));
    setBuiltinProp(proc, internProp("pid"), fromNum((double)getpid()));
    JSObject* stdoutObj = newBuiltinObj(objProto, false);
    addMethod(stdoutObj, "write", natStdoutWrite);
    JSObject* stderrObj = newBuiltinObj(objProto, false);
    addMethod(stderrObj, "write", natStderrWrite);
    setBuiltinProp(proc, internProp("stdout"), fromPtr(TAG_OBJ, stdoutObj));
    setBuiltinProp(proc, internProp("stderr"), fromPtr(TAG_OBJ, stderrObj));
    processVal = fromPtr(TAG_OBJ, proc);
    setBuiltinGlobal("process", processVal);

    JSClosure* reqCl = newClosure(nullptr, natRequire);
    reqCl->props = newBuiltinObj(fnProto, false);
    requireCacheObj = newObject(0, objProto);
    setBuiltinProp(reqCl->props, internProp("cache"), fromPtr(TAG_OBJ, requireCacheObj));
    addMethod(reqCl->props, "resolve", natRequireResolve);
    requireVal = fromPtr(TAG_FUNC, reqCl);
    setBuiltinGlobal("require", requireVal);

    JSObject* expObj = newObject(0, objProto);
    exportsVal = fromPtr(TAG_OBJ, expObj);
    JSObject* modObj = newObject(0, objProto);
    setObjProp(modObj, internProp("exports"), exportsVal);
    moduleVal = fromPtr(TAG_OBJ, modObj);
    setBuiltinGlobal("exports", exportsVal);
    setBuiltinGlobal("module", moduleVal);

    setCliArgs("jsjit", 0, nullptr, 0);
  }
  initTier1Builtins();
  addBuiltinMethodH(this, fnProto, "toString", natFnToStringProxyAware, 0);
#ifdef RIVR_JS_WASM
  initWebAssemblyGlobal(this);
#endif
  if (!first) {  // in the first one they come later
    initLazyGlobal("SharedArrayBuffer", 0);
    initLazyGlobal("Atomics", 0);
  }
  for (JSObject* o : {objProto, fnProto, arrProto, strProto, boolProto, dateProto, reProto, mapProto, setProto, weakMapProto, weakSetProto,
                      weakRefProto, finRegProto, promiseProto, bigIntProto, abProto, dvProto, taProto, errorProto, typeErrorProto,
                      rangeErrorProto, refErrorProto, syntaxErrorProto, uriErrorProto, evalErrorProto, aggErrorProto, suppressedErrorProto,
                      iterProto, iterHelperProto, iterWrapProto, reStrIterProto, arrIterProto, strIterProto, mapIterProto, setIterProto, paramsIterProto, asyncIterProto, genProto, asyncGenProto,
                      asyncFnProto, genFnProto, asyncGenFnProto, dispStackProto, asyncDispStackProto, intlNumProto, intlDtProto, intlColProto,
                      intlPlurProto, intlListProto, intlRtfProto, intlSegProto, intlSegmentsProto, intlSegIterProto, intlDispProto, intlDurProto, intlLocaleProto})
    hideBuiltinClassH(this, o);
  for (JSObject* o : {numProto, symProto})
    hideBuiltinClassH(this, o, true);
  for (JSObject* o : taProtos)
    hideBuiltinClassH(this, o, true);
  for (JSObject* o : {proxyCtor->props, reflObj, intlObj, jsonObj, math})
    hideBuiltinPropsH(this, o, true);
  if (first) {
    builtinGlobalCount = (u32)globals.size();
    std::fill(globalNonEnum.begin(), globalNonEnum.end(), 1);
    addUnmadeBuiltins(0);
    lazyGlobalsReady = true;
    for (const JSObject* o : std::exchange(builtinObjs, {}))
      builtinShapes.push_back(o->shapeId);
  }
  nativeRealm = kAnyRealm;
  gcEnabled = first || hadGc;
  customSpecies = hadSpecies;
}

// The built-in object of the running realm that is there what `v` is in realm 0
JSVal JSRuntime::calleeOfRealm(JSVal fn) {
  Realm& r = *realms[curRealm];
  if (const auto it = r.callees.find(fn); it != r.callees.end())
    return it->second;
  JSVal here = builtinOfRealm(fn);
  if (here == fn) {
    const JSClosure* src = asPtr<JSClosure>(fn);
    const bool prevGc = std::exchange(gcEnabled, false);
    JSClosure* cl = newClosure(nullptr, src->native, src->nupvals);
    gcEnabled = prevGc;
    cl->realm = curRealm;
    cl->nativeName = src->nativeName;
    cl->nativeLen = src->nativeLen;
    cl->flags |= src->flags & (CL_CTOR | CL_NEW_ONLY);
    std::copy_n(src->upvals, src->nupvals, cl->upvals);
    here = fromPtr(TAG_FUNC, cl);
  }
  r.callees.emplace(fn, here);
  return here;
}

JSVal JSRuntime::builtinOfRealm(JSVal v) const {
  if (const auto it = realms[curRealm]->copies.find(v); it != realms[curRealm]->copies.end())
    return it->second;
  size_t at = 0, n = 0;
  const auto find = [&](const void* p) { if (++n; !at && p == asPtr<void>(v)) at = n; };
  const auto none = [&](JSVal) { ++n; };
  realms[0]->own.each([&](JSObject* o) { find(o); }, [&](JSClosure* c) { find(c); }, none);
  if (!at)
    return v;
  n = 0;
  each([&](JSObject* o) { if (++n == at) v = fromPtr(TAG_OBJ, o); }, [&](JSClosure* c) { if (++n == at) v = fromPtr(TAG_FUNC, c); }, none);
  return v;
}

// Called by the host for an interface or function of realm 0 as soon as it is complete
void JSRuntime::addHostKind(JSVal v) {
  const auto snap = [&](JSObject* o, HostKind& kind) {
    std::vector<u32> keys = objAllOwnKeys(o);
    std::vector<u32> own = objOwnKeys(o);
    if (const auto it = accessors.find(o); it != accessors.end())
      for (const auto& a : it->second)
        own.push_back(a.first);
    for (const u32 pid : own)  // state of the host itself
      if (propIsSym[pid] >= 2 && std::find(keys.begin(), keys.end(), pid) == keys.end())
        keys.push_back(pid);
    for (const u32 pid : keys) {
      HostKind::Prop p{pid, {isPropWritable(o, pid), isPropEnumerable(o, pid), isPropConfigurable(o, pid)}, objHasOwnAcc(o, pid), JS_UNDEF, JS_UNDEF};
      if (p.isAcc) {
        const Accessor& a = accessors[o][pid];
        p.val = a.getter;
        p.setter = a.setter;
      } else {
        p.val = getObjProp(o, pid);
        noteShared(p.val);
      }
      kind.props.push_back(p);
    }
  };
  hostKindsYoung = true;
  if (isTag(v, TAG_FUNC)) {
    JSClosure* cl = asPtr<JSClosure>(v);
    bool isHost = isOfHost(v);
    eachWebClass([&](JSObject* proto, const JSClosure* ctor) { isHost |= ctor == cl && proto && hasHostMember(proto, ctor); });
    if (!isHost || (cl->flags & CL_HOST_KIND))
      return;
    cl->flags |= CL_HOST_KIND;
    cl->realm = 0;
    HostKind kind;
    kind.flags = cl->flags;
    if (cl->props)
      snap(cl->props, kind);
    addHostKind(cl->superCtor);
    for (const HostKind::Prop& p : kind.props) {
      if (isTag(p.val, TAG_FUNC) || p.pid == propPrototype)
        addHostKind(p.val);
      addHostKind(p.setter);
    }
    if (!kind.props.empty())
      hostKinds.emplace(v, std::move(kind));
  } else if (isTag(v, TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(v);
    bool isBuiltin = false;
    each([&](const JSObject* b) { isBuiltin |= b == o; }, [](const auto*) {}, [](JSVal) {});
    eachWebClass([&](JSObject* proto, const JSClosure* ctor) { isBuiltin &= proto != o || !hasHostMember(o, ctor); });
    if (isBuiltin || (o->flags & (OBJ_HOST_KIND | OBJ_PROXY)))
      return;
    o->flags |= OBJ_HOST_KIND;
    HostKind kind;
    kind.parent = getProtoVal(v);
    snap(o, kind);
    addHostKind(kind.parent);
    for (const HostKind::Prop& p : kind.props) {
      if (isTag(p.val, TAG_FUNC))
        addHostKind(p.val);
      addHostKind(p.setter);
    }
    hostKinds.emplace(v, std::move(kind));
  }
}

void JSRuntime::fillHostCopy(JSObject* o, const HostKind& kind) {
  const auto view = [&](JSVal v) {
    if (const JSVal c = hostView(v); c != v || !isObjectLike(v))
      return c;
    const JSVal c = builtinOfRealm(v);  // else one of the engine in a class that has others of the host
    return c == v && isTag(v, TAG_FUNC) && !asPtr<JSClosure>(v)->proto ? hostCopy(v) : c;
  };
  bool hasMeta = false;
  for (const HostKind::Prop& p : kind.props) {
    if (p.isAcc) {
      if (p.val != JS_UNDEF)
        defineAccessor(o, p.pid, view(p.val), false);
      if (p.setter != JS_UNDEF)
        defineAccessor(o, p.pid, view(p.setter), true);
    } else {
      setObjProp(o, p.pid, view(p.val));
    }
    if (!p.meta.writable || !p.meta.enumerable || !p.meta.configurable) {
      hasMeta = true;
      propMeta[o][p.pid] = p.meta;
      if (!p.meta.writable)
        markPidRO(p.pid);
    }
  }
  if (hasMeta)
    setObjSlowFlags(o, OBJ_HAS_META);
}

// Runs no script, so nothing can throw
JSVal JSRuntime::hostCopy(JSVal v) {
  if (!curRealm)
    return v;
  Realm& r = *realms[curRealm];
  if (const auto it = r.copies.find(v); it != r.copies.end())
    return it->second;
  const bool prevGc = std::exchange(gcEnabled, false);
  const auto view = [&](JSVal w) {
    const JSVal c = hostView(w);
    return c == w && isObjectLike(w) ? builtinOfRealm(w) : c;
  };
  const auto found = hostKinds.find(v);
  const HostKind* kind = found == hostKinds.end() ? nullptr : &found->second;
  JSVal made;
  if (isTag(v, TAG_FUNC)) {
    const JSClosure* src = asPtr<JSClosure>(v);
    JSClosure* cl = newClosure(nullptr, src->native, src->nupvals);
    made = fromPtr(TAG_FUNC, cl);
    r.copies.emplace(v, made);
    hostOrigins[made] = v;
    cl->proto = src->proto;
    cl->realm = curRealm;
    cl->nativeName = src->nativeName;
    cl->nativeLen = src->nativeLen;
    cl->flags |= (kind ? kind->flags : src->flags) & (CL_CTOR | CL_NEW_ONLY | CL_OWN_PROPS);
    std::copy_n(src->upvals, src->nupvals, cl->upvals);
    cl->superCtor = view(src->superCtor);
    if (src->superProto)
      cl->superProto = asPtr<JSObject>(view(fromPtr(TAG_OBJ, src->superProto)));
    cl->homeObj = view(src->homeObj);
    if (kind) {
      cl->props = newObject(0, nullptr);
      fillHostCopy(cl->props, *kind);
      cl->props->proto = isTag(cl->superCtor, TAG_FUNC) ? funcProps(asPtr<JSClosure>(cl->superCtor)) : funcProtoFor(cl);
      noteShapeProto(cl->props->shapeId, cl->props->proto);
      markProtoChain(cl->props->proto);
    }
  } else {
    JSObject* o = newObject(0, nullptr);
    made = fromPtr(TAG_OBJ, o);
    r.copies.emplace(v, made);
    hostOrigins[made] = v;
    if (kind) {
      fillHostCopy(o, *kind);
      const JSVal parent = view(kind->parent);
      o->proto = isTag(parent, TAG_OBJ) ? asPtr<JSObject>(parent) : nullptr;
      noteShapeProto(o->shapeId, o->proto);
      if (o->proto)
        markProtoChain(o->proto);
    }
    setObjSlowFlags(o, OBJ_PROTO);
  }
  gcEnabled = prevGc;
  return made;
}

bool JSRuntime::newRealm(JSVal global, JSVal self, JSObject* target) {
  const u32 scope = scriptScopeFor(global, self);
  const bool ofGlobal = scope && target == asPtr<JSObject>(global);
  if (ofGlobal)
    target = globalTargetObj(scope);
  if (!scope || scriptScopes[scope].realm || std::any_of(protos.begin(), protos.end(), [&](const auto& p) { return p && p->scope == scope; }))
    return false;
  if (realms.empty()) {
    realms.push_back(std::make_unique<Realm>());
    for (const char* name : {"SharedArrayBuffer", "Atomics"})  // the others get their shapes
      internGlobal(name);
  }
  u32 n = 1;
  while (n < realms.size() && realms[n])
    n++;
  if (n == realms.size())
    realms.emplace_back();
  realms[n] = std::make_unique<Realm>();
  realms[n]->scope = scope;
  scriptScopes[scope].realm = n;
  JSVal roots[3] = {global, self, fromPtr(TAG_OBJ, target)};
  GcFrame gf{gcTop, roots, 3};
  gcTop = &gf;
  {
    const u32 prev = curRealm;
    enterRealm(n);
    realmGlobals = target;
    nextBuiltinShape = 0;
    initBuiltins();
    realmGlobals = nullptr;
    seqPlain = 0;
    realms[n]->globals = target;
    size_t nth = 0;
    each([&](JSObject* o) {
          for (const auto& [v, at] : hostShared)
            if (at.first == nth && o && objHasOwn(o, at.second))
              realms[n]->copies.emplace(v, getObjProp(o, at.second));
          nth++;
        }, [](const auto*) {}, [](JSVal) {});
    std::vector<JSVal> first;
    const auto keep = [&](auto* p, JSVal tag) { first.push_back(p ? fromPtr(tag, p) : JS_UNDEF); };
    realms[0]->own.each([&](JSObject* o) { keep(o, TAG_OBJ); }, [&](JSClosure* c) { keep(c, TAG_FUNC); }, [&](JSVal v) { first.push_back(v); });
    size_t at = 0;
    const auto pair = [&](JSVal v) {
      if (const JSVal f = first[at++]; isObjectLike(v) && v != f)
        hostOrigins[v] = f;
    };
    each([&](JSObject* o) { pair(o ? fromPtr(TAG_OBJ, o) : JS_UNDEF); }, [&](JSClosure* c) { pair(c ? fromPtr(TAG_FUNC, c) : JS_UNDEF); }, pair);
    // The engine makes its objects with what the host has made of these classes
    std::vector<std::pair<JSObject*, JSClosure*>> ofHost;
    realms[0]->own.eachWebClass([&](JSObject* proto, JSClosure* ctor) { ofHost.emplace_back(proto, ctor); });
    size_t web = 0;
    eachWebClass([&](JSObject*& proto, JSClosure*& ctor) {
      const auto [firstProto, firstCtor] = ofHost[web++];
      if (firstCtor && (firstCtor->flags & CL_HOST_KIND))
        ctor = asPtr<JSClosure>(hostView(fromPtr(TAG_FUNC, firstCtor)));
      if (!firstProto || !(firstProto->flags & OBJ_HOST_KIND))
        return;
      JSObject* const plain = std::exchange(proto, asPtr<JSObject>(hostView(fromPtr(TAG_OBJ, firstProto))));
      eachWebClass([&](JSObject* o, const JSClosure*) {
        if (!o || o->proto != plain)
          return;
        o->proto = proto;
        noteShapeProto(o->shapeId, proto);
        markProtoChain(proto);
      });
    });
    enterRealm(prev);
  }
  if (ofGlobal) {
    std::vector<u32> made;
    for (const auto& [pid, meta] : propMeta[target])
      made.push_back(pid);
    for (const u32 pid : made)
      globalFromTarget(scope, pid);
  }
  addUnmadeBuiltins(scope);
  gcTop = gf.prev;
  return true;
}

void JSRuntime::initBufProto() {
  if (bufProtoReady)
    return;
  bufProtoReady = true;
  bool prevGc = gcEnabled;
  gcEnabled = false;
  struct BufM {
    const char* name;
    JSNativeFn fn;
  };
  static constexpr BufM kBufMethods[] = {
      {"toString", natBufToString},
      {"write", natBufWrite},
      {"equals", natBufEquals},
      {"compare", natBufCompare},
      {"copy", natBufCopy},
      {"slice", natTaSubarray},
      {"toJSON", natBufToJSON},
      {"readUInt8", bufReadNum<uint8_t, true>},
      {"readUint8", bufReadNum<uint8_t, true>},
      {"readInt8", bufReadNum<int8_t, true>},
      {"readUInt16LE", bufReadNum<uint16_t, true>},
      {"readUint16LE", bufReadNum<uint16_t, true>},
      {"readUInt16BE", bufReadNum<uint16_t, false>},
      {"readUint16BE", bufReadNum<uint16_t, false>},
      {"readInt16LE", bufReadNum<int16_t, true>},
      {"readInt16BE", bufReadNum<int16_t, false>},
      {"readBigUInt64LE", bufReadBig64<false, true>},
      {"readBigUint64LE", bufReadBig64<false, true>},
      {"readBigUInt64BE", bufReadBig64<false, false>},
      {"readBigUint64BE", bufReadBig64<false, false>},
      {"readBigInt64LE", bufReadBig64<true, true>},
      {"readBigInt64BE", bufReadBig64<true, false>},
      {"readFloatLE", bufReadNum<float, true>},
      {"readFloatBE", bufReadNum<float, false>},
      {"readDoubleLE", bufReadNum<double, true>},
      {"readDoubleBE", bufReadNum<double, false>},
      {"writeUInt8", bufWriteNum<uint8_t, true>},
      {"writeUint8", bufWriteNum<uint8_t, true>},
      {"writeInt8", bufWriteNum<int8_t, true>},
      {"writeUInt16LE", bufWriteNum<uint16_t, true>},
      {"writeUint16LE", bufWriteNum<uint16_t, true>},
      {"writeUInt16BE", bufWriteNum<uint16_t, false>},
      {"writeUint16BE", bufWriteNum<uint16_t, false>},
      {"writeInt16LE", bufWriteNum<int16_t, true>},
      {"writeInt16BE", bufWriteNum<int16_t, false>},
      {"writeBigUInt64LE", bufWriteBig64<true>},
      {"writeBigUint64LE", bufWriteBig64<true>},
      {"writeBigUInt64BE", bufWriteBig64<false>},
      {"writeBigUint64BE", bufWriteBig64<false>},
      {"writeBigInt64LE", bufWriteBig64<true>},
      {"writeBigInt64BE", bufWriteBig64<false>},
      {"writeFloatLE", bufWriteNum<float, true>},
      {"writeFloatBE", bufWriteNum<float, false>},
      {"writeDoubleLE", bufWriteNum<double, true>},
      {"writeDoubleBE", bufWriteNum<double, false>},
  };
  for (const auto& m : kBufMethods)
    setObjProp(bufProto, internProp(m.name), fromPtr(TAG_FUNC, newClosure(nullptr, m.fn)));
  auto addMAlias = [&](const char* n1, const char* n2, JSNativeFn fn) -> JSVal {
    JSVal fv = fromPtr(TAG_FUNC, newClosure(nullptr, fn));
    setObjProp(bufProto, internProp(n1), fv);
    if (n2)
      setObjProp(bufProto, internProp(n2), fv);
    return fv;
  };
  fnBufReadU32LE = addMAlias("readUInt32LE", "readUint32LE", bufReadNum<uint32_t, true>);
  fnBufReadU32BE = addMAlias("readUInt32BE", "readUint32BE", bufReadNum<uint32_t, false>);
  fnBufReadI32LE = addMAlias("readInt32LE", nullptr, bufReadNum<int32_t, true>);
  fnBufReadI32BE = addMAlias("readInt32BE", nullptr, bufReadNum<int32_t, false>);
  fnBufWriteU32LE = addMAlias("writeUInt32LE", "writeUint32LE", bufWriteNum<uint32_t, true>);
  fnBufWriteU32BE = addMAlias("writeUInt32BE", "writeUint32BE", bufWriteNum<uint32_t, false>);
  fnBufWriteI32LE = addMAlias("writeInt32LE", nullptr, bufWriteNum<int32_t, true>);
  fnBufWriteI32BE = addMAlias("writeInt32BE", nullptr, bufWriteNum<int32_t, false>);
  gcEnabled = prevGc;
}

void JSRuntime::initHashProtos() {
  if (hashProtosReady)
    return;
  hashProtosReady = true;
  bool prevGc = gcEnabled;
  gcEnabled = false;
  auto addM = [&](JSObject* o, const char* name, JSNativeFn fn) {
    setObjProp(o, internProp(name), fromPtr(TAG_FUNC, newClosure(nullptr, fn)));
  };
  addM(hashProto, "update", natHashUpdate);
  addM(hashProto, "digest", natHashDigest);
  addM(hmacProto, "update", natHmacUpdate);
  addM(hmacProto, "digest", natHmacDigest);
  gcEnabled = prevGc;
}

void JSRuntime::initDispProtos() {
  defineBuiltinAccH(this, dispStackProto, internProp("disposed"), natDispStackDisposed, false);
  addBuiltinMethodsH(this, dispStackProto, {{"use", natDispUse, 1}, {"adopt", natDispAdopt, 2}, {"defer", natDispDefer, 1}, {"dispose", natDispDispose}, {"move", natDispMove}});
  setObjProp(dispStackProto, propSymDispose, getObjProp(dispStackProto, internProp("dispose")));

  defineBuiltinAccH(this, asyncDispStackProto, internProp("disposed"), natDispStackDisposed, false);
  addBuiltinMethodsH(this, asyncDispStackProto, {{"use", natAsyncDispUse, 1}, {"adopt", natAsyncDispAdopt, 2}, {"defer", natAsyncDispDefer, 1}, {"disposeAsync", natAsyncDispDispose}, {"move", natAsyncDispMove}});
  setObjProp(asyncDispStackProto, propSymAsyncDispose, getObjProp(asyncDispStackProto, internProp("disposeAsync")));
}

JSVal JSRuntime::getTcpNative() {
  if (tcpNativeVal != JS_UNDEF)
    return tcpNativeVal;
  bool prevGc = gcEnabled;
  gcEnabled = false;
  JSObject* o = newObject(0, objProto);
  auto addM = [&](const char* nm, JSNativeFn fn) {
    setObjProp(o, internProp(nm), fromPtr(TAG_FUNC, newClosure(nullptr, fn)));
  };
  addM("listen", natTcpListen);
  addM("accept", natTcpAccept);
  addM("connect", natTcpConnect);
  addM("send", natTcpSend);
  addM("recv", natTcpRecv);
  addM("shutdownWrite", natTcpShutdownWrite);
  addM("close", natTcpClose);
  addM("setIoTick", natSetIoTick);
  tcpNativeVal = fromPtr(TAG_OBJ, o);
  gcEnabled = prevGc;
  return tcpNativeVal;
}

void JSRuntime::ensureWebStreams() {
  if (!enableNodeHostAPIs || webStreamsVal != JS_UNDEF)
    return;
  bool prevLazy = lazyGlobalsReady;
  bool prevGc = gcEnabled;
  lazyGlobalsReady = false;
  gcEnabled = true;
  JSVal res = evalSource(kStreamBootstrapJs, true);
  webStreamsVal = res;
  if (isTag(res, TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(res);
    streamModVal = getObjProp(o, internProp("streamMod"));
    globals[internGlobal("ReadableStream")] = getObjProp(o, internProp("ReadableStream"));
    globals[internGlobal("WritableStream")] = getObjProp(o, internProp("WritableStream"));
    globals[internGlobal("TransformStream")] = getObjProp(o, internProp("TransformStream"));
    globals[internGlobal("ReadableStreamDefaultReader")] = getObjProp(o, internProp("ReadableStreamDefaultReader"));
    globals[internGlobal("WritableStreamDefaultWriter")] = getObjProp(o, internProp("WritableStreamDefaultWriter"));
  }
  lazyGlobalsReady = prevLazy;
  gcEnabled = prevGc;
}

[[gnu::noinline, gnu::cold]] void JSRuntime::ensureAsyncIterator() {
  if (asyncIterInited)
    return;
  asyncIterInited = true;
  bool prevLazy = lazyGlobalsReady;
  lazyGlobalsReady = false;
  static constexpr const char* kSrc = R"JS(
(function(P) {
  function AsyncIterator() {
    if (!new.target || new.target === AsyncIterator)
      throw new TypeError("Abstract class AsyncIterator cannot be directly constructed");
  }
  AsyncIterator.prototype = P;
  Object.defineProperty(P, "constructor", { value: AsyncIterator, writable: true, enumerable: false, configurable: true });
  Object.defineProperty(P, Symbol.toStringTag, { value: "AsyncIterator", writable: false, enumerable: false, configurable: true });
  function chkObj(o) { if (o === null || (typeof o !== "object" && typeof o !== "function")) throw new TypeError("Receiver must be an object"); return o; }
  function chkFn(f) { if (typeof f !== "function") throw new TypeError("Callback must be a function"); return f; }
  function chkLim(n) { const v = Number(n); if (Number.isNaN(v) || v < 0) throw new RangeError("Limit must be non-negative"); return v === Infinity ? Infinity : Math.trunc(v); }
  async function closeIt(it) { try { const r = it.return; if (typeof r === "function") await r.call(it); } catch {} }
  function wrapSync(it) {
    return (async function*() {
      try {
        while (true) {
          const s = it.next();
          if (s.done) return await s.value;
          yield await s.value;
        }
      } finally { if (typeof it.return === "function") await it.return(); }
    })();
  }
  AsyncIterator.from = function from(O) {
    if (O === null || (typeof O !== "object" && typeof O !== "function" && typeof O !== "string"))
      throw new TypeError("AsyncIterator.from requires an object");
    const am = O[Symbol.asyncIterator];
    if (am !== undefined && am !== null) {
      const it = am.call(O);
      if (it && typeof it === "object" && P.isPrototypeOf(it)) return it;
      return (async function*() {
        try { while (true) { const s = await it.next(); if (s.done) return s.value; yield s.value; } }
        finally { await closeIt(it); }
      })();
    }
    const sm = O[Symbol.iterator];
    if (sm !== undefined && sm !== null) return wrapSync(sm.call(O));
    if (P.isPrototypeOf(O)) return O;
    return (async function*() {
      try { while (true) { const s = await O.next(); if (s.done) return s.value; yield s.value; } }
      finally { await closeIt(O); }
    })();
  };
  const defs = {
    map(fn) {
      const it = chkObj(this); chkFn(fn);
      return (async function*() {
        let i = 0;
        try { while (true) { const s = await it.next(); if (s.done) return; yield await fn(s.value, i++); } }
        finally { await closeIt(it); }
      })();
    },
    filter(fn) {
      const it = chkObj(this); chkFn(fn);
      return (async function*() {
        let i = 0;
        try { while (true) { const s = await it.next(); if (s.done) return; if (await fn(s.value, i++)) yield s.value; } }
        finally { await closeIt(it); }
      })();
    },
    take(limit) {
      const it = chkObj(this); let rem = chkLim(limit);
      return (async function*() {
        try { while (rem > 0) { rem--; const s = await it.next(); if (s.done) return; yield s.value; } }
        finally { await closeIt(it); }
      })();
    },
    drop(limit) {
      const it = chkObj(this); let rem = chkLim(limit);
      return (async function*() {
        try {
          while (rem > 0) { rem--; const s = await it.next(); if (s.done) return; }
          while (true) { const s = await it.next(); if (s.done) return; yield s.value; }
        } finally { await closeIt(it); }
      })();
    },
    flatMap(fn) {
      const it = chkObj(this); chkFn(fn);
      return (async function*() {
        let i = 0;
        try {
          while (true) {
            const s = await it.next(); if (s.done) return;
            const inner = await fn(s.value, i++);
            for await (const v of AsyncIterator.from(inner)) yield v;
          }
        } finally { await closeIt(it); }
      })();
    },
    asIndexedPairs() {
      const it = chkObj(this);
      return (async function*() {
        let i = 0;
        try { while (true) { const s = await it.next(); if (s.done) return; yield [i++, s.value]; } }
        finally { await closeIt(it); }
      })();
    },
    async toArray() {
      const it = chkObj(this), out = [];
      while (true) { const s = await it.next(); if (s.done) return out; out.push(s.value); }
    },
    async forEach(fn) {
      const it = chkObj(this); chkFn(fn); let i = 0;
      while (true) { const s = await it.next(); if (s.done) return; await fn(s.value, i++); }
    },
    async reduce(fn, init) {
      const it = chkObj(this); chkFn(fn);
      let has = arguments.length >= 2, acc = init, i = 0;
      if (!has) { const s = await it.next(); if (s.done) throw new TypeError("Reduce of empty async iterator with no initial value"); acc = s.value; i = 1; }
      while (true) { const s = await it.next(); if (s.done) return acc; acc = await fn(acc, s.value, i++); }
    },
    async some(fn) {
      const it = chkObj(this); chkFn(fn); let i = 0;
      while (true) { const s = await it.next(); if (s.done) return false; if (await fn(s.value, i++)) { await closeIt(it); return true; } }
    },
    async every(fn) {
      const it = chkObj(this); chkFn(fn); let i = 0;
      while (true) { const s = await it.next(); if (s.done) return true; if (!(await fn(s.value, i++))) { await closeIt(it); return false; } }
    },
    async find(fn) {
      const it = chkObj(this); chkFn(fn); let i = 0;
      while (true) { const s = await it.next(); if (s.done) return undefined; if (await fn(s.value, i++)) { await closeIt(it); return s.value; } }
    }
  };
  for (const k of Object.keys(defs))
    Object.defineProperty(P, k, { value: defs[k], writable: true, enumerable: false, configurable: true });
  return AsyncIterator;
})
)JS";
  // Each realm has its own prototype, its functions are those of that realm
  JSVal factory = evalInScope(kSrc, true, ~0u, curRealm ? realms[curRealm]->scope : 0);
  JSVal arg = fromPtr(TAG_OBJ, asyncIterProto);
  JSVal ctor = call(factory, JS_UNDEF, &arg, 1);
  if (curRealm) {
    lazyGlobalsReady = prevLazy;
    return;
  }
  u32 gid = internGlobal("AsyncIterator");
  globals[gid] = ctor;
  if (isTag(globalThisVal, TAG_OBJ))
    setObjProp(asPtr<JSObject>(globalThisVal), internProp("AsyncIterator"), ctor);
  lazyGlobalsReady = prevLazy;
}

void JSRuntime::initLazyGlobal(std::string_view name, u32 gid) {
  if (name.empty())
    return;
  const RealmOf realm(this, realmGlobals ? realms[curRealm]->scope : 0);  // globals has those of the first realm
  if (name == "AsyncIterator") {
    ensureAsyncIterator();
    return;
  }
  char c0 = name[0];
  if (enableNodeHostAPIs) {
    if (name == "__import_meta") {
      globals[gid] = makeImportMetaObj(this, currentParseFile.empty() ? "eval.js" : currentParseFile, currentDir);
      return;
    }
    if (name == "ReadableStream" || name == "WritableStream" || name == "TransformStream" ||
        name == "ReadableStreamDefaultReader" || name == "WritableStreamDefaultWriter") {
      ensureWebStreams();
      return;
    }
    if (name == "Headers" || name == "Request" || name == "Response" || name == "fetch") {
      ensureWebFetch();
      return;
    }
    if (name == "Blob" || name == "File" || name == "FormData" || name == "CompressionStream" ||
        name == "DecompressionStream" || name == "CryptoKey") {
      ensureWebRound5Globals();
      return;
    }
    if (name == "MessageChannel" || name == "MessagePort" || name == "WebSocket" ||
        name == "BroadcastChannel" || name == "URLPattern") {
      ensureWebRound6Globals();
      return;
    }
  }
  if (c0 != 'S' && c0 != 'A')
    return;
  bool prevGc = gcEnabled;
  gcEnabled = false;
  const u32 prevNative = std::exchange(nativeRealm, curRealm);
  const auto set = [&](const char* n, JSVal v) {
    if (realmGlobals)
      setBuiltinGlobal(n, v);
    else
      globals[gid] = v;
  };
  // All realms give it the shape that it has in the first one
  const auto make = [&](size_t& at, bool isProto) {
    if (realmGlobals)
      nextBuiltinShape = at;
    else
      at = builtinShapes.size();
    JSObject* o = newBuiltinObjH(this, objProto, isProto);
    if (!realmGlobals)
      builtinShapes.push_back(o->shapeId);
    return o;
  };
  if (name == "SharedArrayBuffer") {
    if (!sabCtor) {
      sabProto = make(sabShapeAt, true);
      addBuiltinAccsH(this, sabProto, {{"byteLength", natAbByteLength<true>, nullptr}, {"maxByteLength", natAbMaxByteLength<true>, nullptr}, {"growable", natSabGrowable, nullptr}});
      addBuiltinMethodsH(this, sabProto, {{"slice", natAbSlice<true>, 2}, {"grow", natSabGrow, 1}});
      setBuiltinPropH(this, sabProto, propSymToStringTag, fromPtr(TAG_STR, newString("SharedArrayBuffer", true)));
      sabCtor = newClosure(nullptr, natSabCtor);
      sabCtor->flags |= CL_CTOR | CL_NEW_ONLY;
      sabCtor->nativeName = "SharedArrayBuffer";
      sabCtor->nativeLen = 1;
      sabCtor->props = newObject(0, fnProto);
      setObjProp(sabCtor->props, propPrototype, fromPtr(TAG_OBJ, sabProto));
      setObjSlowFlags(sabCtor->props, OBJ_HAS_META);
      propMeta[sabCtor->props][propPrototype] = PropMeta{false, false, false};
      const bool hadSpecies = customSpecies;
      defineBuiltinAccH(this, sabCtor->props, propSymSpecies, natSelfIter, false);
      customSpecies = hadSpecies;
      setBuiltinPropH(this, sabProto, propConstructor, fromPtr(TAG_FUNC, sabCtor));
      sabProto->flags |= OBJ_HAS_META;
      ObjSlabPool::markSlow(sabProto);
      propMeta[sabProto][propConstructor] = PropMeta{true, false, true};
    }
    hideBuiltinClassH(this, sabProto);
    set("SharedArrayBuffer", fromPtr(TAG_FUNC, sabCtor));
  } else if (name == "Atomics") {
    if (atomicsVal == JS_UNDEF) {
      JSObject* ao = make(atomicsShapeAt, false);
      addBuiltinMethodsH(this, ao,
                         {{"load", natAtomicsOp<AT_LOAD>, 2},
                          {"store", natAtomicsOp<AT_STORE>, 3},
                          {"add", natAtomicsOp<AT_ADD>, 3},
                          {"sub", natAtomicsOp<AT_SUB>, 3},
                          {"and", natAtomicsOp<AT_AND>, 3},
                          {"or", natAtomicsOp<AT_OR>, 3},
                          {"xor", natAtomicsOp<AT_XOR>, 3},
                          {"exchange", natAtomicsOp<AT_EXCHANGE>, 3},
                          {"compareExchange", natAtomicsOp<AT_CMPXCHG>, 4},
                          {"isLockFree", natAtomicsIsLockFree, 1},
                          {"wait", natAtomicsWait, 4},
                          {"waitAsync", natAtomicsWaitAsync, 4},
                          {"notify", natAtomicsNotify, 3},
                          {"pause", natAtomicsPause}});
      setBuiltinPropH(this, ao, propSymToStringTag, fromPtr(TAG_STR, newString("Atomics", true)));
      hideBuiltinPropsH(this, ao);
      atomicsVal = fromPtr(TAG_OBJ, ao);
    }
    set("Atomics", atomicsVal);
  }
  nativeRealm = prevNative;
  gcEnabled = prevGc;
}

JSVal JSRuntime::getBuiltinModule(std::string_view mod) {
  if (!enableNodeHostAPIs)
    return JS_UNDEF;
  if (mod == "stream" || mod == "stream/promises") {
    ensureWebStreams();
    if (mod == "stream/promises" && isTag(webStreamsVal, TAG_OBJ))
      return getObjProp(asPtr<JSObject>(webStreamsVal), internProp("promises"));
    return streamModVal;
  }
  if (mod == "net") {
    ensureWebFetch();
    return netModVal;
  }
  if (mod == "http") {
    ensureWebFetch();
    return httpModVal;
  }
  bool prevGc = gcEnabled;
  gcEnabled = false;
  JSVal res = JS_UNDEF;
  if (mod == "os") {
    if (osModVal == JS_UNDEF) {
      JSObject* oo = newBuiltinObjH(this, objProto, false);
      addBuiltinMethodsH(this, oo,
                         {{"platform", natOsPlatform},
                          {"arch", natOsArch},
                          {"cpus", natOsCpus},
                          {"hostname", natOsHostname},
                          {"homedir", natOsHomedir},
                          {"tmpdir", natOsTmpdir},
                          {"endianness", natOsEndianness},
                          {"uptime", natOsUptime},
                          {"totalmem", natOsTotalmem},
                          {"freemem", natOsFreemem}});
      setObjProp(oo, internProp("EOL"), fromPtr(TAG_STR, newString("\n", true)));
      osModVal = fromPtr(TAG_OBJ, oo);
    }
    res = osModVal;
  } else if (mod == "zlib") {
    if (zlibModVal == JS_UNDEF) {
      JSObject* zo = newBuiltinObjH(this, objProto, false);
      addBuiltinMethodsH(this, zo,
                         {{"gzipSync", natZlibGzipSync},
                          {"gunzipSync", natZlibGunzipSync},
                          {"deflateSync", natZlibDeflateSync},
                          {"inflateSync", natZlibInflateSync},
                          {"deflateRawSync", natZlibDeflateRawSync},
                          {"inflateRawSync", natZlibInflateRawSync}});
      zlibModVal = fromPtr(TAG_OBJ, zo);
    }
    res = zlibModVal;
  } else if (mod == "child_process") {
    if (cpModVal == JS_UNDEF) {
      JSObject* co = newBuiltinObjH(this, objProto, false);
      addBuiltinMethodsH(this, co,
                         {{"execSync", natCpExecSync},
                          {"execFileSync", natCpExecFileSync},
                          {"spawnSync", natCpSpawnSync},
                          {"exec", natCpExec},
                          {"spawn", natCpSpawn}});
      cpModVal = fromPtr(TAG_OBJ, co);
    }
    res = cpModVal;
  } else if (mod == "fs/promises" || mod == "fs") {
    if (fsPromisesModVal == JS_UNDEF) {
      JSObject* fsp = newBuiltinObjH(this, objProto, false);
      addBuiltinMethodsH(this, fsp,
                         {{"readFile", natFspWrap<natFsReadFileSync>},
                          {"writeFile", natFspWrap<natFsWriteFileSync>},
                          {"appendFile", natFspWrap<natFsAppendFileSync>},
                          {"stat", natFspWrap<natFsStatSync>},
                          {"readdir", natFspWrap<natFsReaddirSync>},
                          {"mkdir", natFspWrap<natFsMkdirSync>},
                          {"rm", natFspWrap<natFsRmSync>},
                          {"unlink", natFspWrap<natFsUnlinkSync>},
                          {"rename", natFspWrap<natFsRenameSync>},
                          {"copyFile", natFspWrap<natFsCopyFileSync>}});
      fsPromisesModVal = fromPtr(TAG_OBJ, fsp);
    }
    if (mod == "fs" && fsModVal == JS_UNDEF) {
      JSObject* fso = newBuiltinObjH(this, objProto, false);
      addBuiltinMethodsH(this, fso,
                         {{"readFileSync", natFsReadFileSync},
                          {"writeFileSync", natFsWriteFileSync},
                          {"appendFileSync", natFsAppendFileSync},
                          {"existsSync", natFsExistsSync},
                          {"statSync", natFsStatSync},
                          {"readdirSync", natFsReaddirSync},
                          {"mkdirSync", natFsMkdirSync},
                          {"rmSync", natFsRmSync},
                          {"unlinkSync", natFsUnlinkSync},
                          {"renameSync", natFsRenameSync},
                          {"copyFileSync", natFsCopyFileSync}});
      setObjProp(fso, internProp("promises"), fsPromisesModVal);
      fsModVal = fromPtr(TAG_OBJ, fso);
    }
    res = (mod == "fs") ? fsModVal : fsPromisesModVal;
  } else if (mod == "path") {
    if (pathModVal == JS_UNDEF) {
      JSObject* po = newBuiltinObjH(this, objProto, false);
      addBuiltinMethodsH(this, po,
                         {{"join", natPathJoin},
                          {"resolve", natPathResolve},
                          {"dirname", natPathDirname},
                          {"basename", natPathBasename},
                          {"extname", natPathExtname},
                          {"normalize", natPathNormalize},
                          {"isAbsolute", natPathIsAbsolute},
                          {"relative", natPathRelative},
                          {"parse", natPathParse},
                          {"format", natPathFormat}});
      setObjProp(po, internProp("sep"), fromPtr(TAG_STR, newString("/", true)));
      setObjProp(po, internProp("delimiter"), fromPtr(TAG_STR, newString(":", true)));
      setObjProp(po, internProp("posix"), fromPtr(TAG_OBJ, po));
      pathModVal = fromPtr(TAG_OBJ, po);
    }
    res = pathModVal;
  } else if (mod == "events") {
    res = eventsModVal;
  } else if (mod == "crypto") {
    gcEnabled = prevGc;
    return getTier1BuiltinModule(mod);
  } else if (mod == "buffer") {
    if (bufferModVal == JS_UNDEF) {
      JSObject* bm = newBuiltinObjH(this, objProto, false);
      setObjProp(bm, internProp("Buffer"), fromPtr(TAG_FUNC, bufferCtor));
      bufferModVal = fromPtr(TAG_OBJ, bm);
    }
    res = bufferModVal;
  } else if (mod == "process") {
    res = processVal;
  }
  gcEnabled = prevGc;
  if (mod == "fs" || mod == "fs/promises" || mod == "zlib")
    return getTier1BuiltinModule(mod);
  if (res != JS_UNDEF)
    return res;
  return getTier1BuiltinModule(mod);
}

void JSRuntime::setCliArgs(const char* prog, int argc, char** argv, int fileIdx) {
  if (!enableNodeHostAPIs)
    return;
  JSArray* sa = newArray(0);
  JSArray* pa = newArray(0);
  arrEnsure(pa, 1);
  pa->data[pa->len++] = fromPtr(TAG_STR, newString(prog ? prog : "jsjit"));
  if (fileIdx > 0 && fileIdx < argc) {
    for (int i = fileIdx; i < argc; i++) {
      JSVal sv = fromPtr(TAG_STR, newString(argv[i]));
      arrAppend(sa, sv);
      arrAppend(pa, sv);
    }
  }
  scriptArgsVal = fromPtr(TAG_ARR, sa);
  globals[internGlobal("scriptArgs")] = scriptArgsVal;
  if (isTag(processVal, TAG_OBJ))
    setObjProp(asPtr<JSObject>(processVal), internProp("argv"), fromPtr(TAG_ARR, pa));
}
