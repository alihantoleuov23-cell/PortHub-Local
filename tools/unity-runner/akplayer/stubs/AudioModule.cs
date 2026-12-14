// Reference stub of UnityEngine.AudioModule (see CoreModule.cs): only what PortHub's sound player calls.
namespace UnityEngine
{
    public sealed class AudioClip : Object
    {
        public static AudioClip Create(string name, int lengthSamples, int channels, int frequency, bool stream) { return null; }
    }

    public sealed class AudioSettings
    {
        public static int outputSampleRate { get { return 0; } }
    }

    public sealed class AudioSource : Behaviour
    {
        public void Play() { }
        public bool bypassListenerEffects { set { } }
        public bool bypassReverbZones { set { } }
        public AudioClip clip { set { } }
        public bool loop { set { } }
        public bool playOnAwake { set { } }
        public int priority { set { } }
        public float spatialBlend { set { } }
        public float volume { set { } }
    }
}
