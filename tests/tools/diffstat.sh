#!/bin/sh
# rivr - tests for tests/tools/diffstat.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
rm -rf "$d"
mkdir -p "$d" || exit 1
export LC_ALL=C

cat > "$d/sample.diff" << 'EOF'
diff --git a/src/foo.c b/src/foo.c
index 1111111..2222222 100644
--- a/src/foo.c
+++ b/src/foo.c
@@ -1,4 +1,5 @@
 int main() {
-    return 0;
+    int x = 1;
+    return x;
 }
diff --git a/README.md b/README.md
--- /dev/null
+++ b/README.md
@@ -0,0 +1,3 @@
+# Title
+
+Hello world.
diff --git a/old.txt b/old.txt
--- a/old.txt
+++ /dev/null
@@ -1,2 +0,0 @@
-gone1
-gone2
diff --git a/img.png b/img.png
Binary files a/img.png and b/img.png differ
EOF

echo "== default"
$PROG < "$d/sample.diff"
echo "-- exit $?"

echo "== -p 0"
$PROG -p 0 "$d/sample.diff"
echo "-- exit $?"

echo "== -s summary"
$PROG -s "$d/sample.diff"
echo "-- exit $?"

echo "== -l list"
$PROG -l "$d/sample.diff"
echo "-- exit $?"

echo "== -t table"
$PROG -t "$d/sample.diff"
echo "-- exit $?"

echo "== -c comment"
$PROG -c -s "$d/sample.diff"
echo "-- exit $?"

echo "== -m merge duplicates"
$PROG -m "$d/sample.diff" "$d/sample.diff"
echo "-- exit $?"

echo "== empty -q"
$PROG -q < /dev/null
echo "-- exit $?"

rm -rf "$d"
