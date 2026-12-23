#!/usr/bin/env python3
"""Build a fixed, offline set of Venture's Android compatibility classes."""
from pathlib import Path
import os
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
VENTURE = ROOT / '.cache/deps/venture/src'
FRAMEWORK = VENTURE / 'runtime/java/framework'
OUT = ROOT / '.cache/stage/quest-java'
SDK = Path(os.environ['ANDROID_HOME']) / 'platforms/android-37.2/android.jar'
# Keep one group per package. As in Venture, a game defining any member owns
# the whole group. Never mix implementations of an outer and inner class.
GROUPS = {
    'metavr.os': ['Build'],
    'horizonos.os': ['Build'],
    'vros.os': ['VrosBuild'],
    'com.oculus.os': ['AnalyticsEvent', 'UnifiedTelemetryLogger'],
    'horizonos.supplement.hzplatformclientcore': ['AndroidHorizonPlatformConfig', 'HorizonPlatformCore'],
    'org.venture_emu.game': ['LegacyInput'],
}


def replace(text, old, new):
    if text.count(old) != 1:
        raise ValueError('Pinned Venture client changed: ' + old)
    return text.replace(old, new)


def generate(base):
    files = []
    classes = base / 'classes'
    classes.mkdir()
    # The phone retains the application context at setup, even for a client
    # which has never used Unity or the native Platform initialization API.
    for package, members in GROUPS.items():
        folder = Path(package.replace('.', '/'))
        src = VENTURE / 'android_app/game' if package == 'org.venture_emu.game' else FRAMEWORK
        for name in members:
            source = src / folder / (name + '.java')
            text = source.read_text()
            if name == 'AndroidHorizonPlatformConfig':
                text = replace(text, 'final String appId;', 'final String appId;\n    final Context context;')
                text = replace(text, 'this.appId = appId;', 'this.appId = appId;\n        this.context = context.getApplicationContext();')
            if name == 'HorizonPlatformCore':
                text = replace(text, '    public HorizonPlatformCore() {}', '''    public HorizonPlatformCore() {}
    private static native void nativeAttach(android.content.Context context);''')
                text = replace(text, 'if (config == null || nativeSetup(config.appId) != 0)', '''if (config == null || config.context == null) throw new IllegalArgumentException("Missing context");
        try {
            System.loadLibrary("ovrplatformloader");
        } catch (UnsatisfiedLinkError absent) {
            System.loadLibrary("ovrplatform");
        }
        nativeAttach(config.context);
        if (nativeSetup(config.appId) != 0)''')
            target = base / folder / source.name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(text)
            files.append(target)
    javac = ['javac', '--release', '11', '-g:none', '-classpath', SDK, '-d', classes]
    subprocess.run([*javac, *files], check=True)
    compiled = sorted(classes.rglob('*.class'))
    subprocess.run(['d8', '--release', '--min-api', '29', '--lib', SDK, '--output', base, *compiled], check=True)
    dex, = base.glob('classes*.dex')
    data = dex.read_bytes()
    lines = ['// Generated from the pinned Venture Android Java sources.',
             'static constexpr unsigned char quest_dex[] = {']
    for offset in range(0, len(data), 24):
        lines.append(','.join(str(b) for b in data[offset:offset+24]) + ',')
    lines += ['};', 'static constexpr unsigned char bootstrap_dex[] = {']
    names = [str(p.relative_to(classes).with_suffix('')).replace('/', '.') for p in compiled]
    groups = []
    for package in GROUPS:
        group = sorted(n for n in names if n.rsplit('.', 1)[0] == package)
        assert group
        groups.append('{' + ','.join('"' + name + '"' for name in group) + '}')
    bootstrap = base / 'QuestJava.java'
    bootstrap.write_text(replace((ROOT / 'native/compat/java/QuestJava.java').read_text(),
                                 '/* generated groups */', ','.join(groups)))
    subprocess.run([*javac, bootstrap], check=True)
    subprocess.run(['d8', '--release', '--min-api', '29', '--lib', SDK, '--output', base,
                    classes / 'org/pocketxr/compat/QuestJava.class'], check=True)
    boot = dex.read_bytes()
    for offset in range(0, len(boot), 24):
        lines.append(','.join(str(b) for b in boot[offset:offset+24]) + ',')
    lines.append('};')
    OUT.mkdir(parents=True, exist_ok=True)
    dst = OUT / 'quest_java.inc'
    content = '\n'.join(lines) + '\n'
    if not dst.exists() or dst.read_text() != content:
        dst.write_text(content)
    print(f'Venture Android compatibility: {len(names)} Java classes, {len(GROUPS)} groups, {len(data)} bytes')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as root:
        generate(Path(root))
