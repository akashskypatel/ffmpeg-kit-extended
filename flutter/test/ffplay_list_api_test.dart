import 'package:ffmpeg_kit_extended_flutter/ffmpeg_kit_extended_flutter.dart';
import 'package:test/test.dart';

void main() {
  group('FFplaySession list API', () {
    test('list commands require an initialized FFmpegKit', () {
      final session = FFplaySession.test(sessionId: 1);

      expect(session.showChapters, throwsStateError);
      expect(session.showFiles, throwsStateError);
      expect(session.hideList, throwsStateError);
      expect(() => session.moveList(1), throwsStateError);
      expect(session.chooseListItem, throwsStateError);
      expect(() => session.searchList('chapter'), throwsStateError);
      expect(() => session.tapList(0, 0), throwsStateError);
      expect(session.isListVisible, throwsStateError);
      expect(session.getCurrentInput, throwsStateError);
    });

    test('FFplayListException reports the command and the AVERROR code', () {
      const error = FFplayListException('ffplay_kit_session_list_tap', -11);

      expect(error.operation, 'ffplay_kit_session_list_tap');
      expect(error.code, -11);
      expect(
        error.toString(),
        'FFplayListException: ffplay_kit_session_list_tap failed with code -11',
      );
    });
  });
}
