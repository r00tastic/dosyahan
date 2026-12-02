import { Component, type ErrorInfo, type ReactNode } from 'react';

interface Props { children: ReactNode }
interface State { error: Error | null }

export class ErrorBoundary extends Component<Props, State> {
  state: State = { error: null };

  static getDerivedStateFromError(error: Error): State {
    return { error };
  }

  componentDidCatch(error: Error, info: ErrorInfo) {
    console.error('Dosyahan UI error', error, info);
  }

  render() {
    if (!this.state.error) return this.props.children;
    return (
      <div style={{ minHeight: '100vh', display: 'grid', placeItems: 'center', padding: 24 }}>
        <div className="card" style={{ maxWidth: 520, textAlign: 'center' }}>
          <h2>Dosyahan bir hatayla karşılaştı</h2>
          <p className="nv-muted" style={{ margin: '10px 0 18px' }}>
            Arayüz beklenmedik bir durumla karşılaştı. Sayfayı yenileyin; sorun sürerse payload günlüklerine bakın.
          </p>
          <button className="btn primary" onClick={() => window.location.reload()}>Sayfayı yenile</button>
        </div>
      </div>
    );
  }
}
