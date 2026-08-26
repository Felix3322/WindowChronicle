using System.Drawing;
using System.Drawing.Imaging;

namespace WindowChronicle;

internal static class ImageCapture
{
    internal const int ExitPrintWindow = 0;
    internal const int ExitScreenFallback = 10;
    internal const int ExitInvalidWindow = 20;
    internal const int ExitCaptureFailed = 21;
    internal const int ExitException = 30;

    internal static void CaptureVirtualDesktop(string outputPath)
    {
        Rectangle bounds = NativeMethods.GetVirtualDesktopRectangle();
        if (bounds.Width <= 0 || bounds.Height <= 0)
            throw new InvalidOperationException("虚拟桌面尺寸无效。");

        using Bitmap bitmap = new(bounds.Width, bounds.Height, PixelFormat.Format24bppRgb);
        using Graphics graphics = Graphics.FromImage(bitmap);
        graphics.CopyFromScreen(bounds.Left, bounds.Top, 0, 0, bounds.Size, CopyPixelOperation.SourceCopy);
        SaveJpeg(bitmap, outputPath, 78L);
    }

    internal static int CaptureWindow(nint hWnd, string outputPath)
    {
        try
        {
            if (!NativeMethods.GetWindowRect(hWnd, out NativeMethods.RECT nativeRect))
                return ExitInvalidWindow;

            Rectangle bounds = nativeRect.ToRectangle();
            long pixels = (long)bounds.Width * bounds.Height;
            if (bounds.Width <= 0 || bounds.Height <= 0 || bounds.Width > 20000 ||
                bounds.Height > 20000 || pixels > 160_000_000L)
                return ExitInvalidWindow;

            string? directory = Path.GetDirectoryName(outputPath);
            if (!string.IsNullOrEmpty(directory))
                Directory.CreateDirectory(directory);

            using Bitmap bitmap = new(bounds.Width, bounds.Height, PixelFormat.Format24bppRgb);
            using Graphics graphics = Graphics.FromImage(bitmap);
            graphics.Clear(Color.Black);

            bool printed;
            nint deviceContext = graphics.GetHdc();
            try
            {
                printed = NativeMethods.PrintWindow(hWnd, deviceContext, 2);
            }
            finally
            {
                graphics.ReleaseHdc(deviceContext);
            }

            int exitCode = ExitPrintWindow;
            if (printed && IsNearlyBlack(bitmap))
                printed = false;

            if (!printed)
            {
                if (NativeMethods.IsIconic(hWnd) || !CopyVisibleScreenArea(graphics, bounds))
                    return ExitCaptureFailed;
                exitCode = ExitScreenFallback;
            }

            SaveJpeg(bitmap, outputPath, 78L);
            return exitCode;
        }
        catch (Exception ex)
        {
            Log.Write("窗口截图工作进程失败: " + ex);
            return ExitException;
        }
    }

    private static bool IsNearlyBlack(Bitmap bitmap)
    {
        int darkSamples = 0;
        int samples = 0;
        for (int y = bitmap.Height / 16; y < bitmap.Height; y += Math.Max(1, bitmap.Height / 8))
        {
            for (int x = bitmap.Width / 16; x < bitmap.Width; x += Math.Max(1, bitmap.Width / 8))
            {
                Color pixel = bitmap.GetPixel(Math.Min(x, bitmap.Width - 1), Math.Min(y, bitmap.Height - 1));
                if (pixel.R + pixel.G + pixel.B < 18)
                    darkSamples++;
                samples++;
            }
        }
        return samples > 0 && darkSamples == samples;
    }

    private static bool CopyVisibleScreenArea(Graphics graphics, Rectangle windowBounds)
    {
        Rectangle visible = Rectangle.Intersect(windowBounds, NativeMethods.GetVirtualDesktopRectangle());
        if (visible.Width <= 0 || visible.Height <= 0)
            return false;

        graphics.CopyFromScreen(
            visible.Left,
            visible.Top,
            visible.Left - windowBounds.Left,
            visible.Top - windowBounds.Top,
            visible.Size,
            CopyPixelOperation.SourceCopy);
        return true;
    }

    private static void SaveJpeg(Image image, string outputPath, long quality)
    {
        ImageCodecInfo? jpegCodec = ImageCodecInfo.GetImageEncoders()
            .FirstOrDefault(codec => codec.FormatID == ImageFormat.Jpeg.Guid);
        if (jpegCodec is null)
        {
            image.Save(outputPath, ImageFormat.Jpeg);
            return;
        }

        using EncoderParameters parameters = new(1);
        using EncoderParameter qualityParameter = new(System.Drawing.Imaging.Encoder.Quality, quality);
        parameters.Param[0] = qualityParameter;
        image.Save(outputPath, jpegCodec, parameters);
    }
}
