function test_mex_eye_webcam()
%TEST_MEX_EYE_WEBCAM  Checks of ysp_eye's webcam backend (backend 'webcam'):
%   the open's cam struct, 'cam_feed', 'cam_stats' and 'cam_lost'.
%   Runs in MATLAB and in Octave. Build first (run build.m), then from this
%   directory: test_mex_eye_webcam. Prints PASS with the number of checks,
%   or stops with the error of the first check that failed.
%
%   The first part needs nothing: the arguments, and the feed's checks on
%   the mouse emulation, which refuses the frame only after the binding took
%   it (ysp_eye:na). The second part runs the backend on ONNX Runtime, the
%   models and the face clip of tools/vendor_eye_cam.py --write --test-data,
%   and prints the cost of one 'cam_feed' at 640 x 480 and 1280 x 720 beside
%   MATLAB's own permute of the frame. It is skipped when an input is
%   missing; with YSP_EYE_CAM_REQUIRE=1 that is an error. Paths: the
%   environment's YSP_ONNXRUNTIME_PATH, YSP_EYE_CAM_MODELS and
%   YSP_EYE_CAM_DATA, else the checkout's third_party/.

    global YSP_CAM_CHECKS %#ok<GVMIS>
    YSP_CAM_CHECKS = 0;
    here = fileparts(mfilename('fullpath'));
    addpath(here);
    [bv, hv] = ysp_eye('version');
    fprintf('ysp_eye %s (ysp/eye.h %s)\n', bv, hv);
    repo = fullfile(here, '..', '..');
    if ispc
        plat = 'win_x64'; lib = 'onnxruntime.dll';
    elseif ismac
        plat = 'osx_arm64'; lib = 'libonnxruntime.dylib';
    else
        plat = 'linux_x64'; lib = 'libonnxruntime.so';
    end
    ort = env_or('YSP_ONNXRUNTIME_PATH', fullfile(repo, 'third_party', 'onnxruntime', plat, lib));
    models = env_or('YSP_EYE_CAM_MODELS', fullfile(repo, 'third_party', 'eye_cam', 'models'));
    data = env_or('YSP_EYE_CAM_DATA', fullfile(repo, 'third_party', 'eye_cam', 'testdata'));

    % ---- arguments, no runtime ----
    expect_error('ysp_eye:arg', @() ysp_eye('open', struct('backend', 'mouse', 'screen', [800 600], 'cam', struct())));
    cam_open = @(cam) ysp_eye('open', struct('backend', 'webcam', 'screen', [800 600], 'cam', cam));
    expect_error('ysp_eye:arg', @() cam_open(struct('model', 'x')));
    expect_error('ysp_eye:arg', @() cam_open(struct('model_dir', 3)));
    expect_error('ysp_eye:arg', @() cam_open(struct('cpus', 1024)));
    expect_error('ysp_eye:arg', @() cam_open(struct('cpus', [1 -1])));
    expect_error('ysp_eye:arg', @() cam_open(struct('cpus', 1.5)));
    expect_error('ysp_eye:arg', @() cam_open(struct('settle', -1)));
    expect_error('ysp_eye:arg', @() cam_open(struct('capture', NaN)));
    expect_error('ysp_eye:arg', @() cam_open(struct('threads', 2.5)));
    expect_error('ysp_eye:arg', @() cam_open(struct('ppd', 1e-50)));
    expect_error('ysp_eye:arg', @() cam_open('models'));
    % the header's own checks come before the runtime's load
    msg = expect_error('ysp_eye:open', @() ysp_eye('open', struct('backend', 'webcam', 'cam', struct('model_dir', '.'))));
    check(~isempty(strfind(msg, 'screen_w')), 'no screen: %s', msg); %#ok<STREMP>
    bad = {struct('threads', 65), struct('workers', 3), struct('max_w', 8), struct('max_rows', 8193)};
    for i = 1:numel(bad)
        c = bad{i};
        c.model_dir = '.';
        msg = expect_error('ysp_eye:open', @() cam_open(c));
        check(~isempty(strfind(msg, 'desc.cam')), 'ranges: %s', msg); %#ok<STREMP>
    end
    msg = expect_error('ysp_eye:open', @() ysp_eye('open', struct('backend', 'webcam', 'screen', [800 600], ...
        'lib_path', fullfile(repo, 'no', 'such', lib), 'cam', struct('model_dir', '.'))));
    check(~isempty(regexpi(msg, 'onnx ?runtime', 'once')), 'no runtime: %s', msg);

    % ---- the feed's checks, on the mouse emulation ----
    m = ysp_eye('open', struct('backend', 'mouse', 'screen', [800 600], 'no_elevate', true));
    img = uint8(randi([0 255], 48, 64, 3));
    expect_error('ysp_eye:na', @() ysp_eye('cam_feed', m, img));        % taken, then refused by the backend
    expect_error('ysp_eye:na', @() ysp_eye('cam_feed', m, img, 1.5));
    expect_error('ysp_eye:na', @() ysp_eye('cam_feed', m, img, []));
    expect_error('ysp_eye:arg', @() ysp_eye('cam_feed', m, double(img)));
    expect_error('ysp_eye:arg', @() ysp_eye('cam_feed', m, img(:, :, 1)));
    expect_error('ysp_eye:arg', @() ysp_eye('cam_feed', m, cat(3, img, img(:, :, 1))));   % H x W x 4
    expect_error('ysp_eye:arg', @() ysp_eye('cam_feed', m, zeros(0, 4, 3, 'uint8')));
    expect_error('ysp_eye:arg', @() ysp_eye('cam_feed', m, img, -1));
    expect_error('ysp_eye:arg', @() ysp_eye('cam_feed', m, img, NaN));
    expect_error('ysp_eye:usage', @() ysp_eye('cam_feed', m));
    expect_error('ysp_eye:na', @() ysp_eye('cam_stats', m));
    expect_error('ysp_eye:na', @() ysp_eye('cam_lost', m, 'gone'));
    ysp_eye('close', m);
    expect_error('ysp_eye:handle', @() ysp_eye('cam_feed', m, img));

    % ---- on ONNX Runtime ----
    missing = {};
    if exist(ort, 'file') ~= 2, missing{end + 1} = 'ONNX Runtime'; end
    if exist(fullfile(models, 'eye_embedding.onnx'), 'file') ~= 2, missing{end + 1} = 'the models'; end
    if exist(fullfile(data, 'face384.rgb'), 'file') ~= 2, missing{end + 1} = 'the face clip'; end
    if ~isempty(missing)
        why = sprintf('no %s (tools/vendor_eye_cam.py --write --test-data)', strjoin(missing, ', '));
        if strcmp(getenv('YSP_EYE_CAM_REQUIRE'), '1')
            error('test_mex_eye_webcam:fail', 'FAIL: %s', why);
        end
        fprintf('the runtime part skipped: %s\n', why);
        fprintf('PASS (%d checks)\n', YSP_CAM_CHECKS);
        return;
    end
    [clip, period] = read_clip(data, 'face384');
    n = size(clip, 4);
    opener = @(cam) open_cam(ort, models, cam);

    % the clip at its frame rate: every frame processed, a face on each, one
    % sample per frame at the capture time given, to the ns
    h = opener(struct());
    info = ysp_eye('info', h);
    check(strcmp(info.backend, 'webcam') && strncmp(info.lib, 'onnxruntime ', 12) && ...
          strncmp(info.model, 'eye-embedding@', 14) && strcmp(info.units, 'screen_px'), 'info');
    fed = feed_clip(h, clip, period, n);
    check(wait_until(@() done(h), 10), 'every frame processed');
    st = ysp_eye('cam_stats', h);
    check(st.fed == n && st.refused == 0 && st.processed + st.dropped == n && st.faces == st.processed && st.faces > 0, ...
          'counts: fed %d processed %d faces %d', st.fed, st.processed, st.faces);
    check(st.stalls == 0 && isnan(st.stalled_since) && ~st.calibrated && st.latency > 0 && st.latency < 5, 'stats');
    check(isequal(fieldnames(st.stages)', {'wait', 'detector', 'landmarks', 'strip', 'embedding', 'total', 'queue'}), ...
          'stage names');
    e = st.stages.embedding;
    check(e.n == st.faces && e.mean > 0 && e.mean <= e.max && e.p50 <= e.p99 && e.p99 <= e.max && e.max < 5, 'embedding times');
    S = ysp_eye('samples', h);
    check(numel(S.t_ns) == st.processed && all(ismember(S.t_ns, fed)), 'sample times are the capture times');
    check(all(isnan(S.x(:))) && all(S.q(:, 1) >= 0 & S.q(:, 1) <= 1), 'no map yet; weights 0 to 1');
    expect_error('ysp_eye:arg', @() ysp_eye('cam_feed', h, zeros(481, 640, 3, 'uint8')));
    st = ysp_eye('cam_stats', h);
    check(st.refused == 1, 'a frame over cam.max_h is refused and counted');
    ysp_eye('close', h);

    % the pixels: one frame twice gives one weight to the bit; another frame,
    % and the frame with its red and blue planes swapped, give others
    h = opener(struct('image_mode', true, 'workers', 1));
    f = clip(:, :, :, 11);
    q = weight(h, f);
    check(q > 0 && q <= 1 && weight(h, f) == q, 'the same frame, the same weight (%.9g)', q);
    fprintf('frame 11 of face384, IMAGE mode: weight %.9g\n', q);
    check(weight(h, clip(:, :, :, 61)) ~= q && weight(h, f(:, :, [3 2 1])) ~= q, 'other pixels, other weights');

    % the camera gone: LOST, then FAILED at the next connect try
    ysp_eye('cam_lost', h, 'unplugged');
    check(wait_until(@() strcmp(ysp_eye('state', h), 'failed'), 30), 'FAILED after cam_lost');
    check(~isempty(strfind(ysp_eye('error', h), 'unplugged')), 'the reason: %s', ysp_eye('error', h)); %#ok<STREMP>
    expect_error('ysp_eye:state', @() ysp_eye('cam_feed', h, f));
    ysp_eye('close', h);
    expect_error('ysp_eye:handle', @() ysp_eye('cam_stats', h));

    % ---- the cost of one 'cam_feed' ----
    % A model folder without models: the runtime loads, the connect fails,
    % and the feed takes frames with no worker beside the measurement.
    empty = tempname();
    mkdir(empty);
    h = ysp_eye('open', struct('backend', 'webcam', 'screen', [1920 1080], 'lib_path', ort, 'no_elevate', true, ...
                               'cam', struct('model_dir', empty)));
    wait_until(@() strcmp(ysp_eye('state', h), 'failed'), 10);
    sizes = [640 480; 1280 720];
    for k = 1:2
        img = uint8(randi([0 255], sizes(k, 2), sizes(k, 1), 3));
        reps = 200;
        tf = zeros(reps, 1);
        tp = zeros(reps, 1);
        for i = 1:reps
            t1 = tic; ysp_eye('cam_feed', h, img); tf(i) = toc(t1);
            t1 = tic; p = permute(img, [3 2 1]); tp(i) = toc(t1); %#ok<NASGU>
        end
        fprintf('cam_feed %4d x %3d: median %.0f us (permute(img, [3 2 1]) alone: %.0f us)\n', sizes(k, 1), ...
                sizes(k, 2), 1e6 * median(tf), 1e6 * median(tp));
    end
    st = ysp_eye('cam_stats', h);
    check(st.fed == 400 && st.processed == 0, 'the cost run: %d fed', st.fed);
    ysp_eye('close', h);
    rmdir(empty);

    fprintf('PASS (%d checks)\n', YSP_CAM_CHECKS);
end

function v = env_or(name, dflt)
    v = getenv(name);
    if isempty(v), v = dflt; end
end

function [clip, period] = read_clip(dir, name)
    % rows of RGB24, frame after frame, to H x W x 3 x n
    fid = fopen(fullfile(dir, [name '.txt']), 'r');
    hdr = fscanf(fid, '%d');
    fclose(fid);
    w = hdr(1); h = hdr(2); n = hdr(3); period = hdr(4) / 1e9;
    fid = fopen(fullfile(dir, [name '.rgb']), 'r');
    raw = fread(fid, Inf, '*uint8');
    fclose(fid);
    clip = permute(reshape(raw(1:w * h * 3 * n), 3, w, h, n), [3 2 1 4]);
end

function h = open_cam(ort, models, cam)
    cam.model_dir = models;
    cam.max_w = 640;
    cam.max_h = 480;
    h = ysp_eye('open', struct('backend', 'webcam', 'screen', [1920 1080], 'lib_path', ort, 'no_elevate', true, ...
                               'retry', 0.2, 'cam', cam));
    check(ysp_eye('wait_running', h, 30), 'RUNNING: %s', ysp_eye('error', h));
end

function fed = feed_clip(h, clip, period, n)
    % the capture times fed, in exact ns (the binding's rounding)
    fed = zeros(n, 1, 'int64');
    t0 = ysp_eye('now');
    for i = 1:n
        t = t0 + (i - 1) * period;
        while ysp_eye('now') < t, pause(0.001); end
        ysp_eye('cam_feed', h, clip(:, :, :, 1 + mod(i - 1, size(clip, 4))), t);
        whole = floor(t);
        fed(i) = int64(whole) * int64(1000000000) + int64(round((t - whole) * 1e9));
    end
end

function ok = done(h)
    st = ysp_eye('cam_stats', h);
    ok = st.processed + st.dropped >= st.fed;
end

function q = weight(h, img)
    % the model's weight for one frame alone (IMAGE mode: no track, no filter)
    before = getfield(ysp_eye('cam_stats', h), 'processed'); %#ok<GFLD>
    ysp_eye('cam_feed', h, img);
    check(wait_until(@() getfield(ysp_eye('cam_stats', h), 'processed') > before, 10), 'the frame processed'); %#ok<GFLD>
    r = ysp_eye('newest_row', h);
    check(r(12) == before + 1, 'the newest sample is the frame''s');
    q = r(8);
end

function ok = wait_until(f, timeout)
    t = tic;
    ok = f();
    while ~ok && toc(t) < timeout
        pause(0.005);
        ok = f();
    end
end

function check(cond, msg, varargin)
    global YSP_CAM_CHECKS %#ok<GVMIS>
    YSP_CAM_CHECKS = YSP_CAM_CHECKS + 1;
    if ~cond
        error('test_mex_eye_webcam:fail', ['FAIL: ' msg], varargin{:});
    end
end

function msg = expect_error(id, f)
    global YSP_CAM_CHECKS %#ok<GVMIS>
    YSP_CAM_CHECKS = YSP_CAM_CHECKS + 1;
    try
        f();
    catch e
        if ~strcmp(e.identifier, id)
            error('test_mex_eye_webcam:fail', 'FAIL: expected %s, got %s: %s', id, e.identifier, e.message);
        end
        msg = e.message;
        return;
    end
    error('test_mex_eye_webcam:fail', 'FAIL: expected %s, nothing was raised', id);
end
