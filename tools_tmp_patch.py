import io

p = 'src/core/cmm_mod_log.cpp'
s = io.open(p, encoding='utf-8', newline='').read()
nl = '\r\n' if '\r\n' in s else '\n'
B = chr(92)
BS = B * 2

# include the persistence header for RestoreLegacyModId
anchor = '#include "../mod_discovery/cmm_registry.h"' + nl
assert s.count(anchor) == 1
s = s.replace(anchor, anchor + '#include "../mod_discovery/cmm_mod_persistence.h"' + nl, 1)

# restore bitmap folder names while migrating the old .logs tree
old = ('        const std::wstring targetDir = rootDir + L"' + BS + '" + entry.cFileName;' + nl)
new = ('        // 旧目录名带大小写位图，还原成原始 mod id 后与 ini、其它文件同处一格' + nl +
       '        // Old folder names carry the case bitmap, so restore the raw mod id and share one folder with the ini and other files' + nl +
       '        const std::wstring restored = RestoreLegacyModId(entry.cFileName);' + nl +
       '        const std::wstring folderName = restored.empty() ? std::wstring(entry.cFileName) : restored;' + nl +
       '        const std::wstring targetDir = rootDir + L"' + BS + '" + folderName;' + nl)
assert s.count(old) == 1, s.count(old)
s = s.replace(old, new, 1)

io.open(p, 'w', encoding='utf-8', newline='').write(s)
print('mod log migration patched')
