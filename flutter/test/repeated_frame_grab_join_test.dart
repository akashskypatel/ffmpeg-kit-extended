// Regression test for issue #49: on Windows, native pthread_join() failed with
// ESRCH for every FFmpeg worker thread, so sessions tore down while workers
// were still running, leaking threads and intermittently crashing the host
// process with an access violation. This mirrors the reporter's workload: one
// JPEG per session from a short H.264 + AAC clip, many times in one process.
@TestOn('vm')
library;

import 'dart:io';

import 'package:ffmpeg_kit_extended_flutter/ffmpeg_kit_extended_flutter.dart';
import 'package:flutter_test/flutter_test.dart';

/// Messages FFmpegKit logs when a native worker join fails or the runtime is
/// quarantined after an incomplete shutdown.
const List<String> _joinFailureMarkers = <String>[
  'pthread_join',
  'ESRCH',
  'quarantined',
];

/// Encoders tried in order to build the input clip. libx264 is only present
/// in GPL bundles; MPEG-4 keeps the test usable with every bundle.
const List<String> _clipEncoders = <String>[
  '-c:v libx264 -pix_fmt yuv420p -c:a aac',
  '-c:v mpeg4 -c:a aac',
  '-c:v mpeg4 -an',
];

int _iterations() {
  final String? value =
      Platform.environment['FFMPEG_KIT_FRAME_GRAB_ITERATIONS'];
  return int.tryParse(value ?? '') ?? 300;
}

Future<String> _createClip(Directory directory) async {
  final String clip = '${directory.path}${Platform.pathSeparator}clip.mp4';
  final List<String> failures = <String>[];
  for (final String encoder in _clipEncoders) {
    final FFmpegSession session = await FFmpegKit.executeAsync(
      '-hide_banner -nostdin -y '
      '-f lavfi -i testsrc=size=320x240:rate=30 '
      '-f lavfi -i sine=frequency=440:sample_rate=44100 '
      '-t 2 $encoder -shortest "$clip"',
    );
    if (ReturnCode.isSuccess(session.getReturnCode())) {
      return clip;
    }
    failures.add('$encoder: ${session.getOutput()}');
  }
  fail('Could not create the input clip:\n${failures.join('\n')}');
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  test(
    'repeated single-frame grabs join every native worker',
    () async {
      await FFmpegKitExtended.initialize();
      final Directory directory =
          await Directory.systemTemp.createTemp('ffk_frame_grab_');
      addTearDown(() => directory.delete(recursive: true));
      final String clip = await _createClip(directory);

      for (int i = 0; i < _iterations(); i++) {
        final String output =
            '${directory.path}${Platform.pathSeparator}f$i.jpg';
        final FFmpegSession session = await FFmpegKit.executeAsync(
          '-ss 1.500 -i "$clip" -vframes 1 -q:v 5 -y "$output"',
        );
        final String log = session.getOutput() ?? '';
        expect(
          ReturnCode.isSuccess(session.getReturnCode()),
          isTrue,
          reason: 'grab $i failed:\n$log',
        );
        expect(File(output).lengthSync(), greaterThan(0),
            reason: 'grab $i wrote no image');
        for (final String marker in _joinFailureMarkers) {
          expect(log, isNot(contains(marker)),
              reason: 'grab $i logged a native join failure:\n$log');
        }
      }
    },
    timeout: const Timeout(Duration(minutes: 10)),
  );
}
