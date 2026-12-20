function test_mex_video()
%TEST_MEX_VIDEO  ysp_video (ysp-vis) in MATLAB or Octave, on the simulated
%   display (no window, no GPU) and miniaudio's null device (no sound card).
%   Checks the frame sequence writer and probe, a movie played to its end
%   with one record per display frame (seconds and int64 ns), each frame
%   against the due rule of its movie time, the controls (pause, seek,
%   seek_frame, show) and their results, the order errors, a movie closed
%   with its gfx, a movie from bytes, the soundtrack on a ysp_audio handle
%   and its pin (ysp_audio('close') is ysp_audio:busy while the movie holds
%   it), a ysp_timeline handle as the movie base, a folder named with
%   U+03A9, a CJK ideograph and an emoji (UTF-8 paths, ysp/video.h 0.6.0),
%   and MPEG-1 when ffmpeg is on the path. Build first (build.m: ysp_audio, ysp_timeline, ysp_vis,
%   ysp_screen, ysp_gfx, ysp_video). Windows and macOS. Prints PASS with the
%   number of checks.

    global YSP_VV_CHECKS %#ok<GVMIS>
    YSP_VV_CHECKS = 0;
    here = fileparts(mfilename('fullpath'));
    addpath(here);
    P = 0.004;                                   % a fast simulated display keeps the test short
    d = tempname();
    mkdir(d);
    cleanup = onCleanup(@() rm_tree(d));         %#ok<NASGU>

    % ---- versions
    [bv, hv] = ysp_video('version');
    check(strcmp(bv, '2.1.0') && ~isempty(regexp(hv, '^\d+\.\d+\.\d+$', 'once')), 'version: binding %s, header %s', bv, hv);
    o = ysp_video('options');
    check(isfield(o, 'loop') && isfield(o, 'hw_decode') && isfield(o, 'timeline') && isfield(o, 'records'), 'options');
    % 'constants': the sets of a record's numbers (2.0.0)
    c = ysp_video('constants');
    check(c.FrameFlag.AUDIO_CLOCK == 16 && c.FrameFlag.PENDING == 1 && c.Decision.SHOWN == 1 && c.Why.MANUAL == 7 && ...
          c.Path.UPLOAD == 1 && c.Tier.SIM == 4 && ~isfield(c, 'F_PENDING') && ~isfield(c, 'Light'), 'constants: the sets');

    % ---- the frame sequence writer and probe
    p30 = fullfile(d, 's30.yspseq');
    fr = zeros(36, 64, 4, 90, 'uint8');
    for i = 1:90, fr(:, :, 1, i) = i - 1; fr(:, :, 4, i) = 255; end
    check(ysp_video('write_seq', p30, fr, 30) == 90, 'write_seq: 90 frames');
    pr = ysp_video('probe', p30);
    check(pr.w == 64 && pr.h == 36 && pr.fps_num == 30 && pr.frames == 90 && pr.duration == 3 && ...
          pr.duration_ns == int64(3e9) && strcmp(pr.codec, 'seq') && strcmp(pr.format, 'rgba8'), 'probe');
    p2398 = fullfile(d, 's2398.yspseq');
    check(ysp_video('write_seq', p2398, fr(:, :, :, 1:48), [24000 1001], 'qoi') == 48, 'write_seq: 24000/1001, QOI');
    pr = ysp_video('probe', p2398);
    check(pr.fps_num == 24000 && pr.fps_den == 1001 && pr.duration_ns == int64(2002000000), 'probe: t(N) = 2.002 s');
    check(ysp_video('write_seq', fullfile(d, 'r8.yspseq'), zeros(8, 16, 5, 'uint8'), 60) == 5, 'write_seq: R8 [h w n]');
    pr = ysp_video('probe', fullfile(d, 'r8.yspseq'));
    check(strcmp(pr.format, 'r8') && pr.w == 16 && pr.h == 8, 'probe: R8, w and h from the array');
    check(ysp_video('write_seq', fullfile(d, 'r16.yspseq'), zeros(8, 16, 3, 'uint16'), 60) == 3, 'write_seq: R16');
    check(ysp_video('write_seq', fullfile(d, 'f.yspseq'), zeros(8, 16, 4, 2, 'single'), 60) == 2, 'write_seq: RGBA32F');
    expect_error('ysp_video:arg', @() ysp_video('write_seq', fullfile(d, 'x.yspseq'), zeros(8, 16, 3, 'int32'), 60));
    expect_error('ysp_video:arg', @() ysp_video('write_seq', fullfile(d, 'x.yspseq'), zeros(8, 16, 3, 'uint8'), 60, 'qoi'));
    expect_error('ysp_video:arg', @() ysp_video('write_seq', fullfile(d, 'x.yspseq'), fr, 0));
    expect_error('ysp_video:arg', @() ysp_video('write_seq', fullfile(d, 'x.yspseq'), fr, 30, 1));   % names only (2.0.0)
    expect_error('ysp_video:not_found', @() ysp_video('probe', fullfile(d, 'missing.yspseq')));

    % ---- a movie played to its end
    h = ysp_screen('open', 'backend', 'sim', 'sim_period', P);
    g = ysp_gfx('open', h, 0.5);
    expect_error('ysp_video:not_found', @() ysp_video('open', g, fullfile(d, 'missing.yspseq')));
    expect_error('ysp_video:arg', @() ysp_video('open', g, p30, 'light', 'nosuch'));
    expect_error('ysp_video:arg', @() ysp_video('open', g, p30, 'light', 1));        % names only (2.0.0)
    expect_error('ysp_video:arg', @() ysp_video('open', g, p30, 'min_tier', 2));
    expect_error('ysp_video:arg', @() ysp_video('open', g, p30, 'nosuch', 1));
    expect_error('ysp_video:arg', @() ysp_video('open', g, p30, 'lead', 2));   % the header's code (video.h 0.6.0)
    expect_error('ysp_video:handle', @() ysp_video('update', h));
    m = ysp_video('open', g, p30);
    check(isa(m, 'uint64'), 'open: a uint64 handle');
    in = ysp_video('info', m);
    check(in.frames == 90 && in.fps == 30 && strcmp(in.backend, 'seq') && strcmp(in.path, 'upload') && ...
          isfield(in.repeats_by, 'cadence'), 'info');
    check(~isempty(strfind(ysp_video('describe', m), 'frame sequence')), 'describe');
    check(isempty(ysp_video('last', m)), 'last: none before an update');
    pid = ysp_video('play', m);
    check(pid > 0 && isempty(ysp_video('result', m, pid)), 'play: an id, its result pending');
    expect_error('ysp_video:order', @() ysp_video('update', m));      % before the screen's begin
    n = play_all(h, g, m, 10000);
    r = ysp_video('records', m);
    check(numel(r) == n - 1, 'records: one per display frame but the last (%d of %d)', numel(r), n);
    % The sim display on the real clock skips vblanks when the host stalls
    % (CI did: 600 display frames for a 3 s movie at 4 ms). A stall over the
    % last frame's window drops it (an event, not a record), so the last
    % record can be an earlier frame. Every frame is shown or dropped.
    in = ysp_video('info', m);
    shown = unique([r([r.decision] == c.Decision.SHOWN).frame]);
    check((r(end).frame == 89 || in.dropped > 0) && numel(shown) + in.dropped == 90, ...
          'records: frames 0..89 shown or dropped (last %d, %d shown, %d dropped)', r(end).frame, numel(shown), in.dropped);
    check(isa(r(1).onset_ns, 'int64') && r(1).onset == double(r(1).onset_ns) / 1e9 && ...
          r(1).residual_ns == r(1).onset_ns - r(1).due_ns, 'records: seconds and int64 ns');
    check(r(1).decision == c.Decision.SHOWN && r(1).why == c.Why.DUE && r(1).frame == 0, 'records: the first frame shown, due (numbers)');
    lead = int64(P * 1e9 / 2);
    ok = true;
    for k = 1:numel(r)
        due = idivide((r(k).movie_t_ns + lead) * int64(30), int64(1e9), 'floor');
        if r(k).frame ~= double(due) && r(k).why == c.Why.DUE, ok = false; end
    end
    check(ok, 'records: each frame is the due frame of its movie time (lead 0.5 period)');
    res = ysp_video('result', m, pid);
    check(strcmp(res.kind, 'play') && res.id == pid && res.frame == 0, 'result: the PLAY record');
    e = ysp_video('events', m);
    check(iscell(e) && strcmp(e{1}.kind, 'open') && ended(r, e, 90), ...
          'events: open ... end (last kind %s, %d dropped)', e{end}.kind, in.dropped);
    st = stalled(e, 90);
    u = union(shown(:), st(:));
    check(isequal(u(:).', 0:89) && isempty(intersect(shown(:), st(:))), ...
          'records: every frame shown, or dropped in a stall (%d shown, %d dropped in a stall)', numel(shown), numel(st));
    check(isempty(ysp_video('records', m)), 'records: drained');
    in = ysp_video('info', m);
    check(in.shown + in.repeated == numel(r) && in.hash_mismatch == 0, 'info: the counts');
    ysp_video('close', m);
    expect_error('ysp_video:handle', @() ysp_video('update', m));

    % ---- the order errors and the draw
    m = ysp_video('open', g, p30, 'inline_decode', true);
    ysp_video('play', m);
    f = ysp_screen('begin', h); %#ok<NASGU>
    check(ysp_video('update', m), 'update: true while playing');
    expect_error('ysp_video:order', @() ysp_video('update', m));      % once a display frame
    expect_error('ysp_video:order', @() ysp_video('draw', m));        % outside the gfx's frame
    ysp_gfx('begin', g);
    expect_error('ysp_video:order', @() ysp_video('update', m));      % a texture changes only between frames
    ysp_video('draw', m, [10 -5 32 18], 15, 0.5, true);
    expect_error('ysp_video:arg', @() ysp_video('draw', m, [1 2 3]));
    ysp_gfx('end', g);
    ysp_screen('flip', h);

    % ---- the controls
    play_all(h, g, m, 10);
    pz = ysp_video('pause', m);
    play_all(h, g, m, 5);
    res = ysp_video('result', m, pz);
    check(strcmp(res.kind, 'pause') && res.movie_t > 0, 'pause: its result');
    ysp_video('records', m);
    sk = ysp_video('seek', m, 2.0, 'paused');
    play_all(h, g, m, 10);
    res = ysp_video('result', m, sk);
    check(strcmp(res.kind, 'seek') && res.target == 60, 'seek: target frame 60');
    check(abs(ysp_video('movie_time', m, ysp_screen('now')) - 2.0) < 1e-9, 'movie_time: paused at t(60)');
    ysp_video('play', m);
    play_all(h, g, m, 10);
    r = ysp_video('records', m);
    check(r(1).frame == 60, 'play after the paused seek goes on from frame 60');
    sf = ysp_video('seek_frame', m, 15);
    play_all(h, g, m, 10);
    res = ysp_video('result', m, sf);
    check(res.target == 15, 'seek_frame: target 15');
    ysp_screen('begin', h);
    ysp_video('show', m, 40);
    ysp_video('update', m);
    ysp_gfx('begin', g); ysp_video('draw', m); ysp_gfx('end', g);
    ysp_screen('flip', h);
    l = ysp_video('last', m);
    check(l.frame == 40 && l.why == c.Why.MANUAL, 'show: frame 40, manual');
    expect_error('ysp_video:arg', @() ysp_video('seek', m, -1));
    expect_error('ysp_video:arg', @() ysp_video('seek', m, 1, 'later'));
    expect_error('ysp_video:arg', @() ysp_video('play', m, 0));
    expect_error('ysp_video:not_found', @() ysp_video('result', m, 10000));

    % ---- a gfx that closes closes its movies
    ysp_gfx('close', g);
    expect_error('ysp_video:closed', @() ysp_video('update', m));
    check(isstruct(ysp_video('records', m)), 'records: readable after the close');
    ysp_video('close', m);
    g = ysp_gfx('open', h, 0.5);

    % ---- bytes: data and index
    fid = fopen(p30, 'r'); bytes = fread(fid, Inf, '*uint8'); fclose(fid);
    m = ysp_video('open', g, '', 'data', bytes, 'records', 16, 'inline_decode', true);
    ysp_video('play', m);
    n = play_all(h, g, m, 10000);
    [r, lost] = ysp_video('records', m);
    e = ysp_video('events', m);
    check(numel(r) == 16 && lost == n - 1 - 16 && ended(r, e, 90), ...
          'data: a movie from bytes; records keeps 16 (%d, %d lost of %d; last frame %d)', numel(r), lost, n - 1, r(end).frame);
    ysp_video('close', m);
    expect_error('ysp_video:arg', @() ysp_video('open', g, p30, 'data', bytes));

    % ---- the soundtrack on a ysp_audio handle, pinned
    a = ysp_audio('open', struct('backend', 'null'));
    wav = fullfile(d, 's30.wav');
    audiowrite(wav, zeros(3 * 48000, 2), 48000);       % 90 frames at 30 fps: 3 s, to the sample
    short = fullfile(d, 'short.wav');
    audiowrite(short, zeros(3 * 48000 - 1, 2), 48000);
    m = ysp_video('open', g, p30);
    expect_error('ysp_video:refused', @() ysp_video('soundtrack', m, a, short));
    ysp_audio('close', a);                              % the refusal kept no pin
    a = ysp_audio('open', struct('backend', 'null'));
    expect_error('ysp_video:arg', @() ysp_video('soundtrack', m, uint64(5), wav));
    ysp_video('soundtrack', m, a, wav, 'ramp', 0.002);
    expect_error('ysp_video:order', @() ysp_video('soundtrack', m, a, wav));
    expect_error('ysp_audio:busy', @() ysp_audio('close', a));
    ysp_video('play', m);
    play_all(h, g, m, 10000);
    r = ysp_video('records', m);
    fl = arrayfun(@(x) bitand(x.flags, c.FrameFlag.AUDIO_CLOCK) ~= 0, r);
    e = ysp_video('events', m);
    check(ended(r, e, 90) && any(fl), 'soundtrack: played; the movie clock followed the sound');
    snd = e(cellfun(@(x) strcmp(x.kind, 'sound'), e));
    check(~isempty(snd) && strcmp(snd{1}.action, 'start') && snd{1}.sample == 0, 'soundtrack: the SOUND start');
    ysp_video('follow_audio', m, []);
    ysp_video('follow_audio', m, a);
    ysp_video('close', m);
    ysp_audio('close', a);                              % the pins went back with the movie
    check(true, 'soundtrack: the Audio closes once the movie has');

    % ---- a ysp_timeline handle as the movie base
    tl = ysp_timeline('open', struct('channels', 1));
    m = ysp_video('open', g, p30, 'timeline', tl, 'base', 1, 'inline_decode', true);
    expect_error('ysp_timeline:busy', @() ysp_timeline('close', tl));
    ysp_video('play', m);
    play_all(h, g, m, 20);
    t = ysp_screen('now');
    check(abs(ysp_timeline('base_time', tl, 1, t) - ysp_video('movie_time', m, t)) < 1e-9, 'timeline: the base is the movie clock');
    ysp_video('close', m);
    ysp_timeline('close', tl);

    % ---- UTF-8 paths (ysp/video.h 0.6.0): a folder outside the ANSI code page
    % Octave 10.1's own fopen, copyfile, rmdir and system() fail on this name
    % (its mkdir works): in Octave only the binding's files go in the folder.
    octave = exist('OCTAVE_VERSION', 'builtin') ~= 0;
    if octave
        uni = char([206 169 95 230 152 160 95 240 159 142 172]);   % Octave's char holds UTF-8 bytes
    else
        uni = char([937 95 26144 95 55356 57260]);                  % MATLAB's char is UTF-16 (a surrogate pair)
    end
    ud = fullfile(d, uni);
    mkdir(ud);
    up = fullfile(ud, 'clip.yspseq');
    check(ysp_video('write_seq', up, fr(:, :, :, 1:10), 30) == 10, 'UTF-8: write_seq in the folder');
    pr = ysp_video('probe', up);
    check(pr.frames == 10, 'UTF-8: probe');
    m = ysp_video('open', g, up);
    ysp_video('play', m);
    play_all(h, g, m, 10000);
    r = ysp_video('records', m);
    check(ended(r, ysp_video('events', m), 10), 'UTF-8: the movie in the folder played');
    ysp_video('close', m);
    expect_error('ysp_video:not_found', @() ysp_video('open', g, '', 'data', bytes, 'index', fullfile(ud, 'missing.yspvi')));
    expect_error('ysp_video:not_found', @() ysp_video('open', g, fullfile(ud, 'missing.yspseq')));
    expect_error('ysp_video:not_found', @() ysp_video('probe', fullfile(ud, 'missing.yspseq')));
    expect_error('ysp_video:not_found', @() ysp_video('write_seq', fullfile(ud, 'no_folder', 'x.yspseq'), fr(:, :, :, 1:2), 30));
    a = ysp_audio('open', struct('backend', 'null'));
    m = ysp_video('open', g, up);
    expect_error('ysp_video:not_found', @() ysp_video('soundtrack', m, a, fullfile(ud, 'missing.wav')));
    if ~octave
        uw = fullfile(ud, 's.wav');
        audiowrite(uw, zeros(16000, 2), 48000);         % 10 frames at 30 fps
        ysp_video('soundtrack', m, a, uw);
        check(true, 'UTF-8: the soundtrack''s WAV in the folder');
    end
    ysp_video('close', m);
    ysp_audio('close', a);

    % ---- MPEG-1, when ffmpeg is on the path
    [st, ~] = system('ffmpeg -version');
    if st == 0
        mp = fullfile(d, 'm30.mpg');
        system(sprintf('ffmpeg -hide_banner -loglevel error -y -f lavfi -i testsrc2=size=160x96:rate=30 -frames:v 60 -c:v mpeg1video -q:v 4 -g 15 -bf 0 -f mpeg "%s"', mp));
        check(ysp_video('make_index', mp) == 60, 'make_index: 60 MPEG-1 frames');
        pr = ysp_video('probe', mp);
        check(strcmp(pr.codec, 'mpeg1') && strcmp(pr.format, 'i420') && strcmp(pr.matrix, 'bt601'), 'probe: MPEG-1');
        m = ysp_video('open', g, mp);
        in = ysp_video('info', m);
        check(strcmp(in.backend, 'plmpeg'), 'MPEG-1 through pl_mpeg');
        ysp_video('play', m);
        play_all(h, g, m, 10000);
        r = ysp_video('records', m);
        in = ysp_video('info', m);
        check(ended(r, ysp_video('events', m), 60) && in.hash_mismatch == 0 && in.ts_mismatch == 0, 'MPEG-1: played, every hash the index''s');
        l = shown_last(h, g, m, 60);
        in = ysp_video('info', m);
        bad = c.FrameFlag.HASH_MISMATCH + c.FrameFlag.TS_MISMATCH + c.FrameFlag.NOT_SHOWN;
        check(~isempty(l) && l.frame == 59 && l.why == c.Why.MANUAL && bitand(l.flags, bad) == 0 && ...
              in.hash_mismatch == 0 && in.ts_mismatch == 0, 'MPEG-1: the last frame shown by hand, its hash the index''s');
        ysp_video('close', m);
        % the index made and read in the UTF-8 folder
        if ~octave
            ump = fullfile(ud, 'm30.mpg');
            fid = fopen(mp, 'r'); mb = fread(fid, Inf, '*uint8'); fclose(fid);
            fid = fopen(ump, 'w'); fwrite(fid, mb, 'uint8'); fclose(fid);
            check(ysp_video('make_index', ump) == 60, 'UTF-8: make_index in the folder');
            m = ysp_video('open', g, ump);
            in = ysp_video('info', m);
            check(strcmp(in.backend, 'plmpeg') && in.frames == 60, 'UTF-8: MPEG-1 with its index in the folder');
            ysp_video('close', m);
        end
    else
        fprintf('skipped MPEG-1: ffmpeg is not on the path\n');
    end

    % ---- functionSignatures.json (MATLAB's tab completion) matches the MEX
    [cmds, ent] = sig_entry(here, 'ysp_video');
    u = unique(cmds);
    check(numel(u) == 25, 'signatures: %d commands', numel(u));
    check(sig_commands_ok(@ysp_video, u, {}) == numel(u), 'signatures: every command is one');
    check(isequal(sig_choices(ent, 'compression'), refused(@() ysp_video('write_seq', 'x', uint8(0), 30, 'zz'))), ...
          'signatures: compression');
    check(isequal(sig_choices(ent, 'backend'), refused(@() ysp_video('make_index', 'x', '', 'backend', 'zz'))), ...
          'signatures: make_index backend');
    check(isequal(sig_choices(ent, 'light'), refused(@() ysp_video('open', g, '', 'light', 'zz'))), 'signatures: light');

    ysp_screen('close', h);
    fprintf('PASS test_mex_video (%d checks)\n', YSP_VV_CHECKS);
end

function rm_tree(d)
    if exist('OCTAVE_VERSION', 'builtin') && ispc
        system(sprintf('rmdir /s /q "%s"', d));   % the temp folder's name is ASCII
    elseif exist('OCTAVE_VERSION', 'builtin')
        system(sprintf('rm -rf "%s"', d));        % Octave's rmdir(d, 's') asks first
    else
        rmdir(d, 's');
    end
end

function n = play_all(h, g, m, limit)
    n = 0;
    while n < limit
        ysp_screen('begin', h);
        playing = ysp_video('update', m);
        ysp_gfx('begin', g);
        ysp_video('draw', m);
        ysp_gfx('end', g);
        ysp_screen('flip', h);
        n = n + 1;
        if ~playing, break; end
    end
    ysp_screen('wait_flip', h);
end

function ok = ended(r, e, frames)
    % The movie played to its last frame: the last record shows it, or a
    % host stall over its window dropped it. The sim display runs on the
    % real clock and skips vblanks when the host stalls. The frames after
    % the last one shown are then DROP records after the END record, which
    % names that frame. video.h's drop run at the end writes them on the
    % END's display frame, the one after the last record: at most one
    % display_late (the END's vblank came more than one after the last
    % record's), then at most one decode_late (from the first frame due
    % before the decode thread made it). Together they cover the frames
    % after the last one shown, each once. A drop for another reason is the
    % player's own bookkeeping, not a stall, so a player that ends early
    % with the display and the decoder on time fails here. A decoder that
    % never makes its last frames passes as decode_late: shown_last()
    % checks that for MPEG-1. The decode thread's DECODE and the
    % soundtrack's SOUND records can land after END in the same stall, so
    % they do not count. macos-latest failed "r(end).frame == 89" once in
    % 10 runs. The Python tests on the Linux desktop, pinned to one CPU
    % beside 12 to 16 busy threads: the same check failed in 5 of 17 runs,
    % the record counts exact.
    k = find(cellfun(@(x) strcmp(x.kind, 'end'), e));
    ok = numel(k) == 1 && e{k}.frame == r(end).frame;
    if ~ok, return; end
    after = e(k + 1:end);
    after = after(~cellfun(@(x) any(strcmp(x.kind, {'decode', 'sound'})), after));
    if isempty(after)
        ok = r(end).frame == frames - 1;
        return;
    end
    nxt = double(r(end).frame) + 1;
    whys = cellfun(@(x) drop_why(x), after, 'UniformOutput', false);
    ok = isequal(whys, {'display_late'}) || isequal(whys, {'decode_late'}) || ...
         isequal(whys, {'display_late', 'decode_late'});
    if ~ok, return; end
    for j = 1:numel(after)
        x = after{j};
        ok = strcmp(x.kind, 'drop') && x.display == r(end).display + 1 && x.frame == nxt && x.count > 0;
        if ~ok, return; end
        nxt = nxt + double(x.count);
    end
    ok = nxt == frames;
end

function w = drop_why(x)
    w = '';
    if isfield(x, 'why'), w = x.why; end
end

function last = shown_last(h, g, m, frames)
    % The decoder makes the last frame: shown by hand ('show'), which waits
    % for that frame alone, on any clock. A real-time play's ended() takes
    % a decode_late drop of the last frames as a stall, so it cannot tell a
    % decoder that loses them at the end of the stream. 'last' keeps the
    % play's last record (frame frames - 1 too, not manual) until the shown
    % one replaces it, so the wait ends on a manual record only.
    c = ysp_video('constants');
    ysp_video('show', m, frames - 1);
    last = [];
    t0 = tic;
    while toc(t0) < 10   % for a loaded host
        play_all(h, g, m, 1);
        last = ysp_video('last', m);
        if ~isempty(last) && last.frame == frames - 1 && last.why == c.Why.MANUAL, break; end
    end
end

function f = stalled(e, frames)
    % The frames a host stall dropped: display_late (the display skipped a
    % vblank) or decode_late (the decode thread had not made the frame by
    % its window). Any other drop of a movie played once at its rate is a
    % fault.
    f = zeros(1, 0);   % a row when nothing dropped: union() of a 0x0 gives a column
    for k = 1:numel(e)
        x = e{k};
        if strcmp(x.kind, 'drop') && any(strcmp(x.why, {'display_late', 'decode_late'}))
            f = [f, mod(double(x.frame) + (0:double(x.count) - 1), frames)]; %#ok<AGROW>
        end
    end
    f = unique(f);
    f = f(:).';
end

function check(cond, msg, varargin)
    global YSP_VV_CHECKS %#ok<GVMIS>
    YSP_VV_CHECKS = YSP_VV_CHECKS + 1;
    if ~cond
        error('test_mex_video:fail', ['FAIL: ' msg], varargin{:});
    end
end

function expect_error(id, f)
    global YSP_VV_CHECKS %#ok<GVMIS>
    YSP_VV_CHECKS = YSP_VV_CHECKS + 1;
    try
        f();
    catch e
        if ~strcmp(e.identifier, id)
            error('test_mex_video:fail', 'FAIL: expected %s, got %s: %s', id, e.identifier, e.message);
        end
        return;
    end
    error('test_mex_video:fail', 'FAIL: expected %s, nothing was raised', id);
end

function [cmds, ent] = sig_entry(here, fn)
    % the commands of fn's entry in functionSignatures.json, and the entry's text
    txt = fileread(fullfile(here, 'functionSignatures.json'));
    jsondecode(txt);   % parses
    k0 = strfind(txt, ['"' fn '": {']);
    ent = entry(txt, k0(1));
    tok = regexp(ent, '"name": "command",\s*"kind": "required",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"', 'tokens');
    cmds = {};
    for i = 1:numel(tok), cmds = [cmds, choices(tok{i}{1})]; end %#ok<AGROW>
end

function c = sig_choices(ent, name)
    % the choices of the first argument called name in an entry
    t = regexp(ent, ['"name": "' name '",\s*"kind": "\w+",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"'], 'tokens', 'once');
    c = choices(t{1});
end

function c = refused(f)
    % the names a MEX refusal lists after "one of"
    c = {};
    try
        f();
    catch e
        c = choices(e.message(strfind(e.message, 'one of'):end));
    end
end

function n = sig_commands_ok(f, cmds, skip)
    % calls each command with a handle of nothing; counts those that are not "unknown command"
    n = 0;
    for i = 1:numel(cmds)
        if any(strcmp(cmds{i}, skip)), n = n + 1; continue; end
        try
            f(cmds{i}, uint64(0));
            n = n + 1;
        catch e
            if isempty(strfind(e.message, 'unknown command')), n = n + 1; end %#ok<STREMP>
        end
    end
end

function c = choices(list)
    % "'a','b'" to {'a', 'b'}
    c = cellfun(@(t) t{1}, regexp(list, '''([a-z0-9_]+)''', 'tokens'), 'UniformOutput', false);
end

function ent = entry(txt, k)
    % the text of the JSON object that starts at the first brace after k
    b = k - 1 + strfind(txt(k:end), '{');
    b = b(1);
    depth = 0;
    for i = b:numel(txt)
        if txt(i) == '{', depth = depth + 1; elseif txt(i) == '}', depth = depth - 1; end
        if depth == 0, break; end
    end
    ent = txt(b:i);
end
