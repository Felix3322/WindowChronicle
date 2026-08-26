namespace WindowChronicle;

internal sealed class CaptureScheduler : IDisposable
{
    private TimeSpan _interval;
    private readonly CaptureService _captureService;
    private readonly Timer _timer;
    private int _captureRunning;
    private bool _paused;
    private bool _disposed;

    internal event Action? CaptureStarted;
    internal event Action<CaptureResult>? CaptureCompleted;
    internal event Action<Exception>? CaptureFailed;

    internal bool IsPaused => _paused;

    internal CaptureScheduler(CaptureService captureService, TimeSpan interval)
    {
        _captureService = captureService;
        _interval = interval;
        _timer = new Timer(_ => QueueCapture(), null, Timeout.InfiniteTimeSpan, Timeout.InfiniteTimeSpan);
    }

    internal void Start()
    {
        _paused = false;
        _timer.Change(TimeSpan.Zero, _interval);
    }

    internal void RequestCaptureNow() => QueueCapture();

    internal void Pause()
    {
        _paused = true;
        _timer.Change(Timeout.InfiniteTimeSpan, Timeout.InfiniteTimeSpan);
    }

    internal void Resume()
    {
        _paused = false;
        _timer.Change(TimeSpan.Zero, _interval);
    }

    internal void SetInterval(TimeSpan interval)
    {
        _interval = interval;
        if (!_paused)
            _timer.Change(_interval, _interval);
    }

    private void QueueCapture()
    {
        if (_disposed || _paused || Interlocked.CompareExchange(ref _captureRunning, 1, 0) != 0)
            return;

        Thread thread = new(() =>
        {
            try
            {
                CaptureStarted?.Invoke();
                CaptureResult result = _captureService.CaptureOnce();
                CaptureCompleted?.Invoke(result);
            }
            catch (Exception ex)
            {
                Log.Write("整次记录失败: " + ex);
                CaptureFailed?.Invoke(ex);
            }
            finally
            {
                Interlocked.Exchange(ref _captureRunning, 0);
            }
        })
        {
            IsBackground = true,
            Name = "WindowChronicle Capture"
        };
        thread.SetApartmentState(ApartmentState.STA);
        thread.Start();
    }

    public void Dispose()
    {
        _disposed = true;
        _timer.Dispose();
    }
}
